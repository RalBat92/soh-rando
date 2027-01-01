#include "Doom.h"

#include <algorithm>
#include <array>
#include <functional>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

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
// Declared in OTRGlobals.h for C files only.
int16_t OTRGetRectDimensionFromLeftEdge(float v);
int16_t OTRGetRectDimensionFromRightEdge(float v);
}

// DOOM: the end of Hyrule. A ~2:15 cinematic in Hyrule Field: a black particle rises in front of Link, opens a
// black hole over the castle, and the hole swallows the field, its actors and Link. See the plan "DOOM, El fin de
// Hyrule".

namespace {

// Tour: after Link is swallowed, the cinematic visits the Market, Kakariko and Hyrule Castle (TourWarp loads each one,
// Tour films it), then ReturnWarp brings it back to the field for the aerial shot and the end.
enum class DoomState { Idle, Pending, ToField, Cinematic, TourWarp, Tour, ReturnWarp, ToHouse, WakeUp };

// Accretion disc tilt; Raul liked both mock-ups, so the cinematic uses both. Style B (the disc seen 30 degrees from
// above, wide open) in the close shots of the birth, the suction and Link's fall; style A (the disc turned 30 degrees
// on screen, seen almost edge-on) in the aerial shot and the end, blending while the camera rises.
constexpr f32 kStyleARollDeg = 30.0f;
constexpr f32 kStyleAInclineDeg = 9.0f;
constexpr f32 kStyleBRollDeg = 0.0f;
constexpr f32 kStyleBInclineDeg = 30.0f;

// Timeline, in game frames (20 per second). The white flash and the warp to the field come before frame 0.
constexpr s32 kWarn = 120;    // the ground trembles, Link turns around
constexpr s32 kCrack = 220;   // a purple crack opens, the black particle peeks out
constexpr s32 kSlow = 320;    // slow motion: the particle rises in front of Link's face
constexpr s32 kName = 345;    // "DOOM / invocado por ..."
constexpr s32 kAscent = 480;  // the particle shoots up over the castle
constexpr s32 kBirth = 560;   // it bursts and the black hole opens
constexpr s32 kSky = 720;     // the sky dies: purple nebula and stars
constexpr s32 kSuck = 920;    // trees, rocks, enemies and debris fly into the hole
constexpr s32 kResist = 1120; // Link braces against the pull
constexpr s32 kScream = 1250; // Link screams
constexpr s32 kDrag = 1280;   // Link is torn off the ground and dragged into the disc
constexpr s32 kGone = 1400;   // Link disappears in the light
constexpr s32 kFar = 1420;    // aerial shot: Hyrule goes dark and falls apart
constexpr s32 kFinal = 1680;  // the hole fills the screen
constexpr s32 kVoid = 1800;   // black screen
constexpr s32 kTextIn = 1810; // final text
constexpr s32 kEnd = 1960;    // erase (or wake up, in the test version)
// The tour happens at kFar, between Link disappearing and the aerial shot; the field timeline waits for it.

// Other places of Hyrule swallowed by the same hole, one short shot each, between Link vanishing and the aerial shot.
struct TourStop {
    s16 entrance;
    const char* name;
    f32 holeForward; // where the hole hangs, from the spawn point along the way Link faces
    f32 holeUp;
    f32 scaleFrom; // hole size during the shot (1 = 100 units of radius)
    f32 scaleTo;
    f32 lookForward; // what the camera frames, besides the hole
    f32 lookUp;
    f32 eyeUpFrom; // camera height over the spawn point (lower in the caves)
    f32 eyeUpTo;
    f32 blockForwardMin; // where pieces of houses, walls and rock break off
    f32 blockForwardMax;
    f32 blockSide;
    f32 blockUpMin;
    f32 blockUpMax;
    f32 blockSizeMin;
    f32 blockSizeMax;
};

// The game picks the adult version of each place by itself. Goron City and Zora's Domain are caves: the hole is kept
// inside the cave (see PlaceTourHole).
constexpr TourStop kTourStops[] = {
    { ENTR_KAKARIKO_VILLAGE_FRONT_GATE, "Kakariko", 2600.0f, 1900.0f, 6.5f, 8.5f, 1100.0f, 300.0f, 220.0f, 320.0f,
      400.0f, 2000.0f, 1100.0f, 40.0f, 620.0f, 50.0f, 140.0f },
    { ENTR_GORON_CITY_UPPER_EXIT, "Goron City", 1100.0f, 250.0f, 3.0f, 4.0f, 700.0f, 0.0f, 150.0f, 230.0f, 300.0f,
      1400.0f, 900.0f, 0.0f, 500.0f, 40.0f, 120.0f },
    { ENTR_ZORAS_DOMAIN_ENTRANCE, "Zora's Domain", 1300.0f, 450.0f, 3.0f, 4.0f, 800.0f, 100.0f, 150.0f, 230.0f, 300.0f,
      1500.0f, 900.0f, 0.0f, 500.0f, 40.0f, 120.0f },
    { ENTR_CASTLE_GROUNDS_SOUTH_EXIT, "Hyrule Castle", 4200.0f, 2800.0f, 9.0f, 11.5f, 2500.0f, 700.0f, 220.0f, 320.0f,
      1800.0f, 3800.0f, 1200.0f, 150.0f, 1300.0f, 100.0f, 280.0f },
};
constexpr s32 kTourCount = (s32)(sizeof(kTourStops) / sizeof(kTourStops[0]));
constexpr s32 kTourShot = 120;         // frames filmed in each place (6 s)
constexpr s32 kTourBase = kSuck + 100; // timeline frame used for the hole's look and timers during the tour
constexpr s32 kTourArrivalWait = 100;  // frames to wait for an arrival cutscene before skipping that place

constexpr s32 kSegs = 96;
constexpr s32 kMaxParticles = 420;
constexpr s32 kMaxChunks = 140;
constexpr s32 kMaxScars = 170;

struct Particle {
    Vec3f pos;
    Vec3f vel;
    Color_RGBA8 color;
    f32 size;
    f32 angle;
    f32 spin;
    f32 corner[4]; // uneven corners, so debris looks like broken shards and not squares
    s16 life;
    bool alive;
};

// A piece of ground torn out of the field: it shakes, breaks loose, flies spinning into the hole and leaves a scar.
struct Chunk {
    Vec3f start;
    Vec3f pos;
    Vec3f size;
    Vec3s rot;
    Vec3s spin;
    s32 startFrame;
    s32 duration;
    f32 lift;
    bool stone; // a block of the Castle Town wall, not a piece of ground
    bool alive;
};

struct Scar {
    Vec3f pos;
    f32 radius;
    s16 yaw;
    bool alive;
};

struct Flyer {
    Actor* actor;
    Vec3f start;
    Vec3f scale;
    s32 startFrame;
    s32 duration;
    s16 spinX;
    s16 spinZ;
};

std::atomic<DoomState> sState{ DoomState::Idle };
std::mutex sStartMutex;
std::string sSummoner;
DoomEndFunc sPendingEnd = nullptr;
DoomEndFunc sOnEnd = nullptr;

s32 sFrame = 0;
bool sArrived = false;
s16 sCamId = CAM_ID_NONE;
s16 sQuakeIdx = -1;
Vec3f sOrigin; // Link's position when the cinematic starts
Vec3f sToHole; // horizontal direction from Link toward the hole (over the open field)
Vec3f sRight;  // horizontal, perpendicular to sToHole
Vec3f sHolePos;
Vec3f sOrbPos;
Vec3f sLinkPos;
Vec3f sDragStart;
f32 sEyeH = 50.0f;
s16 sYawStart = 0;
bool sLinkHeld = false;   // position and spin of Link are driven by the cinematic
bool sLinkTurned = false; // only the yaw is driven
s16 sLinkYaw = 0;
s16 sLinkRotX = 0;
s16 sLinkRotZ = 0;
f32 sLinkScale = 0.01f;
f32 sLinkBaseScale = 0.01f;
std::string sNameText;
std::string sFinalText;
std::string sFinalName;
s32 sCsAction = -1;
s32 sTourIndex = 0;
s32 sTourFrame = 0;
s32 sTourWait = 0;
bool sTourDone = false;
f32 sHoleScaleOverride = -1.0f; // the tour sets the hole's size directly
f32 sTourScaleFit = 1.0f;       // shrinks the hole where a cave is too small for it
// The whole cinematic happens at night, so the hole stands out; the player's real time of day comes back at the end
// and before each new place loads (so each place keeps its daytime people).
constexpr u16 kNightTime = 0x0600; // about 2 AM; under 0xAAB so the sky and the light follow it at once
u16 sSavedDayTime = 0;
bool sNightSaved = false;
std::vector<Vtx> sCrackGroundVtx; // the crack laid over the real ground around sCrackPos
std::vector<Vtx> sCrackGlowGroundVtx;

std::vector<Vtx> sNebulaVtx;
std::vector<Vtx> sGlowVtx;
std::vector<Vtx> sLensVtx;
std::vector<Vtx> sHorizonVtx;
std::vector<Vtx> sDiscFarVtx;
std::vector<Vtx> sDiscNearVtx;
std::vector<Vtx> sOrbVtx;
std::vector<Vtx> sCrackVtx;     // dark cracks, ordered from the center out so they can grow
std::vector<Vtx> sCrackGlowVtx; // violet light from inside the crack
std::vector<Vtx> sChunkVtx;
std::vector<Vtx> sStoneVtx;
std::vector<Vtx> sScarVtx;
std::vector<Vtx> sFlashVtx;
std::vector<Vtx> sParticleVtx;
std::array<Particle, kMaxParticles> sParticles;
std::vector<Flyer> sFlyers;
std::array<Chunk, kMaxChunks> sChunks;
std::array<Scar, kMaxScars> sScars;
// Where the crack opens and the particle comes out: in front of Link and a little to his side, so it never hides
// his face.
Vec3f sCrackPos;
Vec3f sSpawnPos; // where Link arrived, in front of the Castle Town wall

// ---------------------------------------------------------------- math helpers

f32 Lerp(f32 a, f32 b, f32 t) {
    return a + (b - a) * t;
}

f32 Clamp01(f32 x) {
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

f32 Smooth(f32 a, f32 b, f32 x) {
    f32 t = Clamp01((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

// Eased 0..1 progress of the timeline between two frames.
f32 Progress(s32 frame, s32 start, s32 end) {
    return Smooth((f32)start, (f32)end, (f32)frame);
}

f32 Linear(s32 frame, s32 start, s32 end) {
    return Clamp01((f32)(frame - start) / (f32)(end - start));
}

Vec3f V(f32 x, f32 y, f32 z) {
    Vec3f v = { x, y, z };
    return v;
}

Vec3f Add(Vec3f a, Vec3f b) {
    return V(a.x + b.x, a.y + b.y, a.z + b.z);
}

Vec3f Mul(Vec3f a, f32 k) {
    return V(a.x * k, a.y * k, a.z * k);
}

Vec3f LerpV(Vec3f a, Vec3f b, f32 t) {
    return V(Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t));
}

Vec3f Bezier(Vec3f a, Vec3f b, Vec3f c, f32 t) {
    return LerpV(LerpV(a, b, t), LerpV(b, c, t), t);
}

f32 Length(Vec3f v) {
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}

// A point around Link: `toward` units toward the hole, `side` to the right, `up` above his feet.
Vec3f Around(f32 toward, f32 side, f32 up) {
    return V(sOrigin.x + sToHole.x * toward + sRight.x * side, sOrigin.y + up,
             sOrigin.z + sToHole.z * toward + sRight.z * side);
}

// Smooth, repeatable pseudo-noise in 0..1 used to break up the gas and the nebula.
f32 Noise(f32 r, f32 a) {
    return 0.5f + 0.25f * sinf(a * 7.0f + r * 13.0f + 1.3f) + 0.15f * sinf(a * 17.0f - r * 29.0f + 4.1f) +
           0.10f * sinf(a * 31.0f + r * 5.0f + 2.7f);
}

u8 ToU8(f32 x) {
    return (u8)(x < 0.0f ? 0.0f : (x > 255.0f ? 255.0f : x));
}

Color_RGBA8 Rgba(f32 r, f32 g, f32 b, f32 a) {
    Color_RGBA8 c = { ToU8(r), ToU8(g), ToU8(b), ToU8(a) };
    return c;
}

// White at the inner edge of the disc, gold in the middle, orange outside.
Color_RGBA8 DiscGradient(f32 t, f32 alpha) {
    t = Clamp01(t);
    if (t < 0.5f) {
        f32 k = t * 2.0f;
        return Rgba(255.0f, Lerp(248.0f, 190.0f, k), Lerp(230.0f, 80.0f, k), alpha);
    }
    f32 k = t * 2.0f - 1.0f;
    return Rgba(255.0f, Lerp(190.0f, 110.0f, k), Lerp(80.0f, 30.0f, k), alpha);
}

Vtx MakeVtx(f32 x, f32 y, f32 z, Color_RGBA8 c) {
    Vtx v = {};
    v.v.ob[0] = (s16)x;
    v.v.ob[1] = (s16)y;
    v.v.ob[2] = (s16)z;
    v.v.cn[0] = c.r;
    v.v.cn[1] = c.g;
    v.v.cn[2] = c.b;
    v.v.cn[3] = c.a;
    return v;
}

// ---------------------------------------------------------------- meshes
// Meshes are lists of quads (4 vertices each). One unit of radius is 100 in vertex space (scale 1 = 100 game units).

template <typename ColorFn>
void AddRing(std::vector<Vtx>& out, f32 r0, f32 r1, s32 radialSteps, f32 a0, f32 a1, s32 segs, f32 yStretch,
             ColorFn color) {
    for (s32 k = 0; k < radialSteps; k++) {
        f32 ra = Lerp(r0, r1, (f32)k / radialSteps);
        f32 rb = Lerp(r0, r1, (f32)(k + 1) / radialSteps);
        for (s32 i = 0; i < segs; i++) {
            f32 aa = Lerp(a0, a1, (f32)i / segs);
            f32 ab = Lerp(a0, a1, (f32)(i + 1) / segs);
            out.push_back(MakeVtx(cosf(aa) * ra * 100.0f, sinf(aa) * ra * 100.0f * yStretch, 0, color(ra, aa)));
            out.push_back(MakeVtx(cosf(aa) * rb * 100.0f, sinf(aa) * rb * 100.0f * yStretch, 0, color(rb, aa)));
            out.push_back(MakeVtx(cosf(ab) * rb * 100.0f, sinf(ab) * rb * 100.0f * yStretch, 0, color(rb, ab)));
            out.push_back(MakeVtx(cosf(ab) * ra * 100.0f, sinf(ab) * ra * 100.0f * yStretch, 0, color(ra, ab)));
        }
    }
}

void AddQuad(std::vector<Vtx>& out, f32 cx, f32 cy, f32 half, Color_RGBA8 c) {
    out.push_back(MakeVtx(cx - half, cy - half, 0, c));
    out.push_back(MakeVtx(cx + half, cy - half, 0, c));
    out.push_back(MakeVtx(cx + half, cy + half, 0, c));
    out.push_back(MakeVtx(cx - half, cy + half, 0, c));
}

void BuildStaticMeshes() {
    if (!sHorizonVtx.empty()) {
        return;
    }
    const f32 tau = 2.0f * (f32)M_PI;

    // 1. Nebula: purple and blue clouds in a slow spiral, with stars, big and see-through.
    AddRing(sNebulaVtx, 1.1f, 7.5f, 16, 0.0f, tau, kSegs, 1.0f, [](f32 r, f32 a) {
        f32 n = Noise(r * 0.7f, a);
        f32 arm = 0.5f + 0.5f * cosf(2.0f * (a - 1.6f * logf(r + 0.3f)) + 3.0f * n);
        f32 fall = expf(-powf(r / 4.6f, 1.6f)) * Smooth(1.0f, 1.9f, r);
        f32 alpha = 150.0f * arm * arm * fall * (0.55f + 0.9f * n);
        f32 blue = Noise(r * 1.3f + 3.0f, a * 0.5f);
        return Rgba(Lerp(160.0f, 70.0f, blue), Lerp(50.0f, 55.0f, blue), Lerp(235.0f, 180.0f, blue), alpha);
    });
    u32 seed = 12345;
    auto rnd = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return (f32)((seed >> 8) & 0xFFFF) / 65535.0f;
    };
    // Stars: small soft dots (bright center that fades out), not squares.
    for (s32 i = 0; i < 240; i++) {
        f32 r = Lerp(1.7f, 9.5f, rnd());
        f32 a = rnd() * tau;
        f32 size = Lerp(0.6f, 1.6f, rnd() * rnd());
        f32 bright = Lerp(140.0f, 255.0f, rnd());
        f32 cx = cosf(a) * r * 100.0f, cy = sinf(a) * r * 100.0f;
        for (s32 j = 0; j < 6; j++) {
            f32 a0 = tau * j / 6.0f, a1 = tau * (j + 1) / 6.0f;
            Color_RGBA8 core = Rgba(255.0f, 248.0f, 255.0f, bright);
            Color_RGBA8 edge = Rgba(200.0f, 170.0f, 255.0f, 0.0f);
            sNebulaVtx.push_back(MakeVtx(cx, cy, 0, core));
            sNebulaVtx.push_back(MakeVtx(cx + cosf(a0) * size, cy + sinf(a0) * size, 0, edge));
            sNebulaVtx.push_back(MakeVtx(cx + cosf(a1) * size, cy + sinf(a1) * size, 0, edge));
            sNebulaVtx.push_back(MakeVtx(cx, cy, 0, core));
        }
    }

    // 5. Glow: golden halo around everything.
    AddRing(sGlowVtx, 0.95f, 2.8f, 8, 0.0f, tau, kSegs, 1.0f, [](f32 r, f32 a) {
        f32 t = Clamp01((r - 0.95f) / (2.8f - 0.95f));
        return Rgba(255.0f, 170.0f, 70.0f, 175.0f * (1.0f - t) * (1.0f - t));
    });

    // 3. Ring of light: the disc's light bent around the sphere, bright on top, thinner below, brighter on the left.
    for (s32 k = 0; k < 6; k++) {
        f32 u0 = (f32)k / 6.0f;
        f32 u1 = (f32)(k + 1) / 6.0f;
        for (s32 i = 0; i < kSegs; i++) {
            f32 a0 = tau * i / kSegs;
            f32 a1 = tau * (i + 1) / kSegs;
            auto point = [](f32 a, f32 u, f32* x, f32* y, Color_RGBA8* c) {
                f32 top = 0.55f + 0.45f * sinf(a);
                f32 width = 0.56f * top;
                f32 r = 1.04f + width * u;
                f32 dopp = 0.6f + 0.4f * (-cosf(a));
                f32 n = Noise(r, a);
                f32 alpha = 255.0f * top * dopp * (1.0f - u) * (0.75f + 0.5f * n);
                *x = cosf(a) * r * 100.0f;
                *y = sinf(a) * r * 100.0f * 1.1f;
                *c = DiscGradient(u * 0.6f, alpha);
            };
            f32 x, y;
            Color_RGBA8 c;
            point(a0, u0, &x, &y, &c);
            sLensVtx.push_back(MakeVtx(x, y, 0, c));
            point(a0, u1, &x, &y, &c);
            sLensVtx.push_back(MakeVtx(x, y, 0, c));
            point(a1, u1, &x, &y, &c);
            sLensVtx.push_back(MakeVtx(x, y, 0, c));
            point(a1, u0, &x, &y, &c);
            sLensVtx.push_back(MakeVtx(x, y, 0, c));
        }
    }

    // 4. Horizon: perfect black sphere with a thin sharp rim of light.
    const Color_RGBA8 black = { 0, 0, 0, 255 };
    AddRing(sHorizonVtx, 0.0f, 0.99f, 1, 0.0f, tau, kSegs, 1.0f, [black](f32 r, f32 a) { return black; });
    AddRing(sHorizonVtx, 0.99f, 1.05f, 2, 0.0f, tau, kSegs, 1.0f, [](f32 r, f32 a) {
        f32 t = Clamp01((r - 0.99f) / 0.06f);
        return Rgba(255.0f, 240.0f, 210.0f, 235.0f * (1.0f - t));
    });

    // The black particle: black core with a violet glow.
    AddRing(sOrbVtx, 0.0f, 0.55f, 1, 0.0f, tau, 32, 1.0f, [black](f32 r, f32 a) { return black; });
    AddRing(sOrbVtx, 0.55f, 1.0f, 2, 0.0f, tau, 32, 1.0f, [](f32 r, f32 a) {
        f32 t = Clamp01((r - 0.55f) / 0.45f);
        return Rgba(Lerp(140.0f, 60.0f, t), Lerp(40.0f, 0.0f, t), Lerp(240.0f, 120.0f, t), 235.0f * (1.0f - t));
    });

    // The crack: a dark pit in the ground with jagged cracks that branch out, and violet light from inside.
    AddRing(sCrackGlowVtx, 0.0f, 1.0f, 3, 0.0f, tau, 32, 1.0f,
            [](f32 r, f32 a) { return Rgba(150.0f, 60.0f, 240.0f, 170.0f * (1.0f - r) * (1.0f - r)); });
    {
        struct Seg {
            f32 x0, y0, x1, y1, w0, w1, d;
        };
        std::vector<Seg> segs;
        // Walks a jagged line outward from (x, y), getting thinner, and sometimes splits off a smaller branch.
        std::function<void(f32, f32, f32, f32, f32, f32, s32)> grow = [&](f32 x, f32 y, f32 a, f32 w, f32 d, f32 len,
                                                                          s32 depth) {
            s32 steps = 4 + (s32)(rnd() * 4.0f);
            f32 step = len / steps;
            for (s32 i = 0; i < steps && w > 0.6f; i++) {
                a += (rnd() - 0.5f) * 0.9f;
                f32 nx = x + cosf(a) * step, ny = y + sinf(a) * step;
                f32 nw = w * Lerp(0.72f, 0.88f, rnd());
                segs.push_back({ x, y, nx, ny, w, nw, d });
                if (depth < 2 && rnd() < 0.35f) {
                    grow(nx, ny, a + (rnd() < 0.5f ? -1.0f : 1.0f) * Lerp(0.5f, 1.1f, rnd()), nw * 0.7f, d + step,
                         len * 0.45f, depth + 1);
                }
                x = nx;
                y = ny;
                w = nw;
                d += step;
            }
        };
        for (s32 i = 0; i < 8; i++) {
            f32 a = tau * i / 8.0f + 0.5f * rnd();
            grow(cosf(a) * 30.0f, sinf(a) * 30.0f, a, Lerp(11.0f, 16.0f, rnd()), 0.0f, Lerp(150.0f, 260.0f, rnd()), 0);
        }
        std::sort(segs.begin(), segs.end(), [](const Seg& p, const Seg& q) { return p.d < q.d; });
        // The pit: black center with a dark grey rim.
        AddRing(sCrackVtx, 0.0f, 0.24f, 1, 0.0f, tau, 20, 1.0f,
                [](f32 r, f32 a) { return Rgba(4.0f, 2.0f, 8.0f, 255.0f); });
        AddRing(sCrackVtx, 0.24f, 0.36f, 1, 0.0f, tau, 20, 1.0f, [](f32 r, f32 a) {
            f32 t = Clamp01((r - 0.24f) / 0.12f);
            return Rgba(Lerp(20.0f, 70.0f, t), Lerp(14.0f, 60.0f, t), Lerp(28.0f, 66.0f, t), 255.0f * (1.0f - t));
        });
        for (const Seg& sg : segs) {
            f32 dx = sg.x1 - sg.x0, dy = sg.y1 - sg.y0;
            f32 l = sqrtf(dx * dx + dy * dy) + 0.001f;
            f32 px = -dy / l, py = dx / l;
            // The lit lip of the cut on one side, then the dark inside of the crack.
            // Dim colours: the crack is seen at night and is not lit by the game's lights.
            Color_RGBA8 lip = Rgba(62.0f, 54.0f, 46.0f, 220.0f);
            Color_RGBA8 lipEdge = Rgba(50.0f, 44.0f, 38.0f, 0.0f);
            f32 lw0 = sg.w0 * 0.4f, lw1 = sg.w1 * 0.4f;
            sCrackVtx.push_back(
                MakeVtx(sg.x0 + px * (sg.w0 * 0.5f + lw0), sg.y0 + py * (sg.w0 * 0.5f + lw0), 0, lipEdge));
            sCrackVtx.push_back(
                MakeVtx(sg.x1 + px * (sg.w1 * 0.5f + lw1), sg.y1 + py * (sg.w1 * 0.5f + lw1), 0, lipEdge));
            sCrackVtx.push_back(MakeVtx(sg.x1 + px * sg.w1 * 0.5f, sg.y1 + py * sg.w1 * 0.5f, 0, lip));
            sCrackVtx.push_back(MakeVtx(sg.x0 + px * sg.w0 * 0.5f, sg.y0 + py * sg.w0 * 0.5f, 0, lip));
            Color_RGBA8 c = Rgba(10.0f, 6.0f, 16.0f, 250.0f);
            Color_RGBA8 deep = Rgba(34.0f, 14.0f, 52.0f, 250.0f);
            sCrackVtx.push_back(MakeVtx(sg.x0 + px * sg.w0 * 0.5f, sg.y0 + py * sg.w0 * 0.5f, 0, deep));
            sCrackVtx.push_back(MakeVtx(sg.x1 + px * sg.w1 * 0.5f, sg.y1 + py * sg.w1 * 0.5f, 0, deep));
            sCrackVtx.push_back(MakeVtx(sg.x1 - px * sg.w1 * 0.5f, sg.y1 - py * sg.w1 * 0.5f, 0, c));
            sCrackVtx.push_back(MakeVtx(sg.x0 - px * sg.w0 * 0.5f, sg.y0 - py * sg.w0 * 0.5f, 0, c));
        }
    }

    // A piece of torn ground: grass on top, earth below, narrowing into rock (origin at the top face, 1 = 100).
    {
        const f32 top = 50.0f, mid = 40.0f, bottom = 26.0f;
        const f32 yTop = 0.0f, yMid = -15.0f, yBottom = -60.0f;
        Color_RGBA8 grass = Rgba(66.0f, 118.0f, 42.0f, 255.0f);
        Color_RGBA8 grassDark = Rgba(48.0f, 88.0f, 32.0f, 255.0f);
        Color_RGBA8 earth = Rgba(104.0f, 70.0f, 40.0f, 255.0f);
        Color_RGBA8 rock = Rgba(58.0f, 50.0f, 48.0f, 255.0f);
        auto quad = [](f32 x0, f32 y0, f32 z0, f32 x1, f32 y1, f32 z1, f32 x2, f32 y2, f32 z2, f32 x3, f32 y3, f32 z3,
                       Color_RGBA8 c0, Color_RGBA8 c1, Color_RGBA8 c2, Color_RGBA8 c3) {
            sChunkVtx.push_back(MakeVtx(x0, y0, z0, c0));
            sChunkVtx.push_back(MakeVtx(x1, y1, z1, c1));
            sChunkVtx.push_back(MakeVtx(x2, y2, z2, c2));
            sChunkVtx.push_back(MakeVtx(x3, y3, z3, c3));
        };
        quad(-top, yTop, -top, top, yTop, -top, top, yTop, top, -top, yTop, top, grass, grassDark, grass, grassDark);
        const f32 sx[4] = { -1, 1, 1, -1 };
        const f32 sz[4] = { -1, -1, 1, 1 };
        for (s32 i = 0; i < 4; i++) {
            s32 j = (i + 1) % 4;
            f32 shade = 0.7f + 0.1f * i;
            Color_RGBA8 e = Rgba(earth.r * shade, earth.g * shade, earth.b * shade, 255.0f);
            Color_RGBA8 r = Rgba(rock.r * shade, rock.g * shade, rock.b * shade, 255.0f);
            Color_RGBA8 g = Rgba(grassDark.r * shade, grassDark.g * shade, grassDark.b * shade, 255.0f);
            quad(sx[i] * top, yTop, sz[i] * top, sx[j] * top, yTop, sz[j] * top, sx[j] * mid, yMid, sz[j] * mid,
                 sx[i] * mid, yMid, sz[i] * mid, g, g, e, e);
            quad(sx[i] * mid, yMid, sz[i] * mid, sx[j] * mid, yMid, sz[j] * mid, sx[j] * bottom, yBottom,
                 sz[j] * bottom, sx[i] * bottom, yBottom, sz[i] * bottom, e, e, r, r);
        }
        quad(-bottom, yBottom, -bottom, bottom, yBottom, -bottom, bottom, yBottom, bottom, -bottom, yBottom, bottom,
             rock, rock, rock, rock);
    }

    // A block torn out of the Castle Town wall: light grey stone, darker on the sides and below.
    {
        Color_RGBA8 light = Rgba(190.0f, 186.0f, 170.0f, 255.0f);
        Color_RGBA8 mid = Rgba(150.0f, 146.0f, 132.0f, 255.0f);
        Color_RGBA8 dark = Rgba(98.0f, 94.0f, 86.0f, 255.0f);
        const f32 h = 50.0f;
        const f32 px[8] = { -h, h, h, -h, -h, h, h, -h };
        const f32 py[8] = { h, h, h, h, -h, -h, -h, -h };
        const f32 pz[8] = { -h, -h, h, h, -h, -h, h, h };
        const s32 faces[6][4] = { { 0, 1, 2, 3 }, { 4, 5, 6, 7 }, { 0, 1, 5, 4 },
                                  { 1, 2, 6, 5 }, { 2, 3, 7, 6 }, { 3, 0, 4, 7 } };
        const Color_RGBA8 faceColor[6] = { light, dark, mid, light, mid, dark };
        for (s32 i = 0; i < 6; i++) {
            for (s32 k = 0; k < 4; k++) {
                s32 v = faces[i][k];
                // Slightly uneven corners so it reads as broken masonry.
                f32 j = 1.0f + 0.12f * sinf((f32)(v * 7 + i));
                sStoneVtx.push_back(MakeVtx(px[v] * j, py[v] * j, pz[v] * j, faceColor[i]));
            }
        }
    }

    // The scar a piece leaves in the ground: an uneven black hole with a faint violet edge.
    AddRing(sScarVtx, 0.0f, 1.0f, 3, 0.0f, tau, 24, 1.0f, [](f32 r, f32 a) {
        f32 edge = 0.75f + 0.25f * Noise(0.3f, a * 0.7f);
        f32 t = Clamp01(r / edge);
        if (t < 0.7f) {
            return Rgba(3.0f, 1.0f, 8.0f, 245.0f);
        }
        f32 k = (t - 0.7f) / 0.3f;
        return Rgba(Lerp(40.0f, 110.0f, k), Lerp(10.0f, 40.0f, k), Lerp(70.0f, 190.0f, k), Lerp(235.0f, 0.0f, k));
    });

    // The flash at the birth of the hole.
    AddRing(sFlashVtx, 0.0f, 1.0f, 4, 0.0f, tau, 48, 1.0f, [](f32 r, f32 a) {
        return Rgba(255.0f, Lerp(250.0f, 200.0f, r), Lerp(235.0f, 120.0f, r), 255.0f * (1.0f - r * r));
    });
}

// 2. Accretion disc, rebuilt every frame so its gas streaks turn. The half behind the hole (top, local y > 0) is
// drawn before the horizon and the front half after it.
void BuildDisc(f32 spin) {
    const f32 r0 = 1.42f, r1 = 3.4f;
    auto color = [spin, r0, r1](f32 r, f32 a) {
        f32 t = Clamp01((r - r0) / (r1 - r0));
        f32 bright = powf(1.0f - 0.6f * t, 1.2f);
        f32 streak = 0.62f + 0.38f * sinf(r * 23.0f + 4.0f * Noise(r, a - spin));
        f32 dopp = 0.25f + 0.75f * (0.5f - 0.5f * cosf(a)); // the left side turns toward the camera and shines more
        f32 edge = Smooth(r0, r0 + 0.12f, r) * (1.0f - Smooth(r1 - 0.5f, r1, r));
        f32 alpha = 255.0f * Clamp01(bright * streak * (0.35f + 0.9f * dopp)) * edge;
        return DiscGradient(t, alpha);
    };
    sDiscFarVtx.clear();
    sDiscNearVtx.clear();
    AddRing(sDiscFarVtx, r0, r1, 10, 0.0f, (f32)M_PI, kSegs / 2, 1.0f, color);
    AddRing(sDiscNearVtx, r0, r1, 10, (f32)M_PI, 2.0f * (f32)M_PI, kSegs / 2, 1.0f, color);
}

// ---------------------------------------------------------------- drawing

enum class Orient { Billboard, Flat, Disc };

f32 sDiscIncline = 0.0f; // radians, set each frame by DrawHole

// 0 = style B, 1 = style A.
f32 DiscStyleA(s32 f);

void DrawMesh(Gfx*& dl, PlayState* play, std::vector<Vtx>& vtx, Vec3f pos, f32 scale, f32 roll, Orient orient, u8 alpha,
              s32 id, size_t maxQuads = SIZE_MAX) {
    if (scale <= 0.0f || alpha == 0 || vtx.empty()) {
        return;
    }
    ::FrameInterpolation_RecordOpenChild(&sState, id);
    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    if (orient == Orient::Flat) {
        Matrix_RotateX(-(f32)M_PI / 2.0f, MTXMODE_APPLY);
        Matrix_RotateZ(roll, MTXMODE_APPLY);
    } else {
        Matrix_ReplaceRotation(&play->billboardMtxF);
        Matrix_RotateZ(roll, MTXMODE_APPLY);
        if (orient == Orient::Disc) {
            Matrix_RotateX(-((f32)M_PI / 2.0f - sDiscIncline), MTXMODE_APPLY);
        }
    }
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(dl++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPSetPrimColor(dl++, 0, 0, 255, 255, 255, alpha);
    for (size_t i = 0; i + 3 < vtx.size() && i / 4 < maxQuads; i += 4) {
        gSPVertex(dl++, (uintptr_t)&vtx[i], 4, 0);
        gSP2Triangles(dl++, 0, 1, 2, 0, 0, 2, 3, 0);
    }
    ::FrameInterpolation_RecordCloseChild();
}

// Size of the hole (1 = 100 game units of radius) along the timeline.
f32 HoleScale(s32 f) {
    if (sHoleScaleOverride > 0.0f) {
        return sHoleScaleOverride;
    }
    if (f < kBirth) {
        return 0.0f;
    }
    f32 s = 7.0f * (1.0f - powf(1.0f - Linear(f, kBirth, kBirth + 40), 3.0f));
    s += 2.0f * Progress(f, kSky, kSuck);
    s += 3.0f * Progress(f, kSuck, kFar);
    s += 8.0f * Progress(f, kFar, kFinal);
    // The end: the hole keeps growing a little while the camera flies into it.
    s += 4.0f * Progress(f, kFinal, kVoid);
    return s;
}

f32 DiscStyleA(s32 f) {
    return Progress(f, kFar + 40, kFinal - 60);
}

// Tremors make the glow breathe.
f32 GlowPulse(s32 f) {
    f32 strength = 0.12f + 0.25f * Progress(f, kSuck, kFar);
    return 1.0f + strength * sinf((f32)f * 0.45f) * sinf((f32)f * 0.17f);
}

// Back layers: nebula, glow and the half of the disc behind the hole.
void DrawHoleBack(Gfx*& dl, PlayState* play, s32 f) {
    f32 scale = HoleScale(f);
    if (scale <= 0.0f) {
        return;
    }
    f32 a = DiscStyleA(f);
    const f32 deg = (f32)M_PI / 180.0f;
    const f32 roll = Lerp(kStyleBRollDeg, kStyleARollDeg, a) * deg;
    sDiscIncline = Lerp(kStyleBInclineDeg, kStyleAInclineDeg, a) * deg;
    f32 t = (f32)f;
    f32 skyIn = Progress(f, kBirth + 20, kSky + 60);
    // The nebula turns once every ~40 s, the disc once every ~4 s.
    DrawMesh(dl, play, sNebulaVtx, sHolePos, scale, t * (2.0f * (f32)M_PI / 800.0f), Orient::Billboard,
             ToU8(255.0f * skyIn), 10);
    f32 pulse = GlowPulse(f);
    DrawMesh(dl, play, sGlowVtx, sHolePos, scale * pulse, 0.0f, Orient::Billboard, ToU8(230.0f * pulse), 11);
    BuildDisc(t * (2.0f * (f32)M_PI / 80.0f));
    DrawMesh(dl, play, sDiscFarVtx, sHolePos, scale, roll, Orient::Disc, 255, 12);
}

// Front layers: ring of light, the black horizon (it covers any debris that reaches the center) and the front half
// of the disc.
void DrawHoleFront(Gfx*& dl, PlayState* play, s32 f) {
    f32 scale = HoleScale(f);
    if (scale <= 0.0f) {
        return;
    }
    f32 a = DiscStyleA(f);
    const f32 deg = (f32)M_PI / 180.0f;
    const f32 roll = Lerp(kStyleBRollDeg, kStyleARollDeg, a) * deg;
    sDiscIncline = Lerp(kStyleBInclineDeg, kStyleAInclineDeg, a) * deg;
    f32 pulse = GlowPulse(f);
    DrawMesh(dl, play, sLensVtx, sHolePos, scale, roll, Orient::Billboard, ToU8(220.0f + 35.0f * (pulse - 1.0f)), 13);
    DrawMesh(dl, play, sHorizonVtx, sHolePos, scale, 0.0f, Orient::Billboard, 255, 14);
    DrawMesh(dl, play, sDiscNearVtx, sHolePos, scale, roll, Orient::Disc, 255, 15);
}

void DrawParticles(Gfx*& dl, PlayState* play) {
    MtxF& bb = play->billboardMtxF;
    Vec3f right = V(bb.mf[0][0], bb.mf[0][1], bb.mf[0][2]);
    Vec3f up = V(bb.mf[1][0], bb.mf[1][1], bb.mf[1][2]);
    sParticleVtx.clear();
    for (Particle& p : sParticles) {
        if (!p.alive) {
            continue;
        }
        Vec3f rel = V(p.pos.x - sOrigin.x, p.pos.y - sOrigin.y, p.pos.z - sOrigin.z);
        if (fabsf(rel.x) > 30000.0f || fabsf(rel.y) > 30000.0f || fabsf(rel.z) > 30000.0f) {
            continue;
        }
        Color_RGBA8 lit = p.color;
        Color_RGBA8 shade = Rgba(p.color.r * 0.55f, p.color.g * 0.55f, p.color.b * 0.55f, p.color.a);
        for (s32 k = 0; k < 4; k++) {
            f32 a = p.angle + (f32)k * ((f32)M_PI / 2.0f);
            f32 r = p.size * p.corner[k];
            Vec3f corner = Add(rel, Add(Mul(right, cosf(a) * r), Mul(up, sinf(a) * r)));
            sParticleVtx.push_back(MakeVtx(corner.x, corner.y, corner.z, k < 2 ? lit : shade));
        }
    }
    if (sParticleVtx.empty()) {
        return;
    }
    ::FrameInterpolation_RecordOpenChild(&sParticles, 0);
    Matrix_Translate(sOrigin.x, sOrigin.y, sOrigin.z, MTXMODE_NEW);
    gSPMatrix(dl++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPSetPrimColor(dl++, 0, 0, 255, 255, 255, 255);
    for (size_t i = 0; i + 3 < sParticleVtx.size(); i += 4) {
        gSPVertex(dl++, (uintptr_t)&sParticleVtx[i], 4, 0);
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

// The save file's name, from the file-select alphabet to plain text.
std::string SaveFileName() {
    std::string out;
    for (s32 i = 0; i < 8; i++) {
        u8 c = gSaveContext.playerName[i];
        if (c <= 0x09) {
            out.push_back((char)('0' + c));
        } else if (c >= 0x0A && c <= 0x23) {
            out.push_back((char)('A' + c - 0x0A));
        } else if (c >= 0x24 && c <= 0x3D) {
            out.push_back((char)('a' + c - 0x24));
        } else if (c == 0x3F) {
            out.push_back('-');
        } else if (c == 0x40) {
            out.push_back('.');
        } else {
            out.push_back(' ');
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    while (!out.empty() && out.front() == ' ') {
        out.erase(out.begin());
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

void SetupTextMode(Gfx*& o) {
    gDPPipeSync(o++);
    gDPSetOtherMode(o++,
                    G_AD_DISABLE | G_CD_DISABLE | G_CK_NONE | G_TC_FILT | G_TF_BILERP | G_TT_NONE | G_TL_TILE |
                        G_TD_CLAMP | G_TP_NONE | G_CYC_1CYCLE | G_PM_NPRIMITIVE,
                    G_AC_NONE | G_ZS_PRIM | G_RM_XLU_SURF | G_RM_XLU_SURF2);
    gDPSetCombineLERP(o++, 0, 0, 0, PRIMITIVE, TEXEL0, 0, PRIMITIVE, 0, 0, 0, 0, PRIMITIVE, TEXEL0, 0, PRIMITIVE, 0);
}

void DrawTextShadowed(Gfx*& o, const std::string& s, f32 y, f32 scale, Color_RGBA8 color) {
    Color_RGBA8 shadow = { 0, 0, 0, color.a };
    DrawText(o, s, SCREEN_WIDTH / 2.0f + scale, y + scale, scale, shadow);
    DrawText(o, s, SCREEN_WIDTH / 2.0f, y, scale, color);
}

// ---------------------------------------------------------------- sound

void PlaySfx(u16 sfx, f32 volume = 1.0f) {
    static f32 sVolume;
    sVolume = volume;
    Audio_PlaySfxGeneral(sfx, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &sVolume, &gSfxDefaultReverb);
}

// ---------------------------------------------------------------- game state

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

void SetCamera(PlayState* play, Vec3f at, Vec3f eye, f32 fov) {
    if (sCamId != CAM_ID_NONE && Play_GetCamera(play, sCamId) != nullptr) {
        Play_CameraSetAtEye(play, sCamId, &at, &eye);
        Play_CameraSetFov(play, sCamId, fov);
    }
}

// Like SetCamera, with the picture turned by `roll` radians around the view direction.
void SetCameraRolled(PlayState* play, Vec3f at, Vec3f eye, f32 fov, f32 roll) {
    if (sCamId == CAM_ID_NONE || Play_GetCamera(play, sCamId) == nullptr) {
        return;
    }
    Vec3f d = V(at.x - eye.x, at.y - eye.y, at.z - eye.z);
    f32 len = Length(d);
    if (len < 1.0f) {
        return;
    }
    d = Mul(d, 1.0f / len);
    // right = d x worldUp, trueUp = right x d
    Vec3f r = V(-d.z, 0.0f, d.x);
    f32 rl = Length(r);
    if (rl < 0.001f) {
        r = V(1.0f, 0.0f, 0.0f);
    } else {
        r = Mul(r, 1.0f / rl);
    }
    Vec3f u = V(r.y * d.z - r.z * d.y, r.z * d.x - r.x * d.z, r.x * d.y - r.y * d.x);
    Vec3f up = Add(Mul(u, cosf(roll)), Mul(r, sinf(roll)));
    Play_CameraSetAtEyeUp(play, sCamId, &at, &eye, &up);
    Play_CameraSetFov(play, sCamId, fov);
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

void StopQuake() {
    if (sQuakeIdx >= 0) {
        Quake_RemoveFromIdx(sQuakeIdx);
    }
    sQuakeIdx = -1;
}

void SetLinkCsAction(PlayState* play, s32 action) {
    if (sCsAction != action) {
        sCsAction = action;
        Player_SetCsActionWithHaltedActors(play, nullptr, (u8)action);
    }
}

// ---------------------------------------------------------------- particles and flying actors

f32 Rand(f32 lo, f32 hi) {
    return Lerp(lo, hi, Rand_ZeroOne());
}

void SpawnParticles(s32 count, Vec3f center, f32 rMin, f32 rMax, f32 sizeScale) {
    for (Particle& p : sParticles) {
        if (count <= 0) {
            break;
        }
        if (p.alive) {
            continue;
        }
        f32 a = Rand(0.0f, 2.0f * (f32)M_PI);
        f32 r = Rand(rMin, rMax);
        p.pos = V(center.x + cosf(a) * r, center.y + Rand(-30.0f, 20.0f), center.z + sinf(a) * r);
        p.vel = V(Rand(-2.0f, 2.0f), Rand(2.0f, 9.0f), Rand(-2.0f, 2.0f));
        f32 kind = Rand_ZeroOne();
        if (kind < 0.4f) { // earth
            f32 k = Rand(0.6f, 1.0f);
            p.color = Rgba(95.0f * k, 62.0f * k, 36.0f * k, 255.0f);
            p.size = Rand(8.0f, 26.0f) * sizeScale;
        } else if (kind < 0.7f) { // grass
            f32 k = Rand(0.6f, 1.0f);
            p.color = Rgba(70.0f * k, 120.0f * k, 40.0f * k, 255.0f);
            p.size = Rand(4.0f, 14.0f) * sizeScale;
        } else if (kind < 0.9f) { // golden sparks
            p.color = Rgba(255.0f, Rand(180.0f, 230.0f), 90.0f, 230.0f);
            p.size = Rand(2.0f, 6.0f) * sizeScale;
        } else { // purple sparks
            p.color = Rgba(190.0f, 100.0f, 255.0f, 220.0f);
            p.size = Rand(2.0f, 7.0f) * sizeScale;
        }
        p.angle = Rand(0.0f, 6.28f);
        p.spin = Rand(-0.3f, 0.3f);
        for (s32 k = 0; k < 4; k++) {
            p.corner[k] = Rand(0.45f, 1.3f);
        }
        if (Rand_ZeroOne() < 0.4f) {
            p.corner[(s32)Rand(0.0f, 3.99f)] = 0.05f; // a triangle shard
        }
        p.life = 420;
        p.alive = true;
        count--;
    }
}

void UpdateParticles(s32 f) {
    f32 holeRadius = HoleScale(f) * 100.0f;
    for (Particle& p : sParticles) {
        if (!p.alive) {
            continue;
        }
        Vec3f d = V(sHolePos.x - p.pos.x, sHolePos.y - p.pos.y, sHolePos.z - p.pos.z);
        f32 dist = Length(d);
        if (dist < holeRadius * 1.3f || --p.life <= 0) {
            p.alive = false;
            continue;
        }
        Vec3f dir = Mul(d, 1.0f / dist);
        f32 flat = sqrtf(dir.x * dir.x + dir.z * dir.z) + 0.001f;
        Vec3f swirl = V(dir.z / flat, 0.0f, -dir.x / flat);
        f32 pull = 0.5f + 2600.0f / (dist + 500.0f);
        Vec3f accel = Add(Mul(dir, pull), Add(Mul(swirl, 0.9f), V(0.0f, 0.25f, 0.0f)));
        p.vel = Add(Mul(p.vel, 0.985f), accel);
        p.pos = Add(p.pos, p.vel);
        p.angle += p.spin;
        // Shrink as they fall into the light.
        if (dist < holeRadius * 2.5f) {
            p.size *= 0.95f;
        }
    }
}

void ClearParticles() {
    for (Particle& p : sParticles) {
        p.alive = false;
    }
}

bool ActorStillExists(PlayState* play, Actor* target) {
    for (s32 cat = 0; cat < ACTORCAT_MAX; cat++) {
        for (Actor* a = play->actorCtx.actorLists[cat].head; a != nullptr; a = a->next) {
            if (a == target) {
                return a->update != nullptr || a->draw != nullptr;
            }
        }
    }
    return false;
}

bool IsFlying(Actor* actor) {
    for (const Flyer& fl : sFlyers) {
        if (fl.actor == actor) {
            return true;
        }
    }
    return false;
}

// Trees, rocks, bushes, enemies and other loose things near Link are torn off and thrown into the hole.
void GrabActors(PlayState* play, s32 f, s32 maxNew, f32 maxDist, bool frontOnly = false) {
    // People first, so they are seen flying before the props run out.
    static const s32 kCats[] = { ACTORCAT_NPC, ACTORCAT_ENEMY, ACTORCAT_PROP, ACTORCAT_MISC, ACTORCAT_ITEMACTION };
    Player* player = GET_PLAYER(play);
    for (s32 cat : kCats) {
        for (Actor* a = play->actorCtx.actorLists[cat].head; a != nullptr && maxNew > 0; a = a->next) {
            if (a->draw == nullptr || a->update == nullptr || IsFlying(a)) {
                continue;
            }
            if (player != nullptr &&
                (a == player->naviActor || a == player->heldActor || a->parent == &player->actor)) {
                continue;
            }
            if (a->id == ACTOR_EN_HORSE || a->id == ACTOR_EN_ELF) {
                continue;
            }
            Vec3f pos = a->world.pos;
            if (Math_Vec3f_DistXYZ(&pos, &sOrigin) > maxDist) {
                continue;
            }
            // In the tour the camera looks ahead from the spawn point: only what is in front of it is worth taking.
            if (frontOnly && (pos.x - sOrigin.x) * sToHole.x + (pos.z - sOrigin.z) * sToHole.z < 100.0f) {
                continue;
            }
            Flyer fl;
            fl.actor = a;
            fl.start = pos;
            fl.scale = a->scale;
            fl.startFrame = f;
            fl.duration = (s32)Rand(70.0f, 120.0f);
            fl.spinX = (s16)Rand(-0x900, 0x900);
            fl.spinZ = (s16)Rand(-0x900, 0x900);
            sFlyers.push_back(fl);
            maxNew--;
        }
    }
}

void UpdateFlyers(PlayState* play, s32 f) {
    for (size_t i = 0; i < sFlyers.size();) {
        Flyer& fl = sFlyers[i];
        if (!ActorStillExists(play, fl.actor)) {
            sFlyers.erase(sFlyers.begin() + i);
            continue;
        }
        f32 t = Linear(f, fl.startFrame, fl.startFrame + fl.duration);
        f32 tt = t * t;
        Vec3f lift = Add(LerpV(fl.start, sHolePos, 0.3f), V(0.0f, 500.0f, 0.0f));
        Actor* a = fl.actor;
        a->world.pos = Bezier(fl.start, lift, sHolePos, tt);
        a->shape.rot.x += fl.spinX;
        a->shape.rot.z += fl.spinZ;
        f32 k = 1.0f - Smooth(0.55f, 1.0f, t);
        a->scale = V(fl.scale.x * k, fl.scale.y * k, fl.scale.z * k);
        if (t >= 1.0f) {
            Actor_Kill(a);
            sFlyers.erase(sFlyers.begin() + i);
            continue;
        }
        i++;
    }
}

// Ground height under (x, z), or false where there is no floor.
bool FloorAt(PlayState* play, f32 x, f32 z, f32 probeY, f32* outY) {
    CollisionPoly* poly = nullptr;
    Vec3f probe = V(x, probeY, z);
    f32 y = BgCheck_EntityRaycastFloor1(&play->colCtx, &poly, &probe);
    if (poly == nullptr || y <= BGCHECK_Y_MIN + 1.0f) {
        return false;
    }
    *outY = y;
    return true;
}

void ClearChunks() {
    for (Chunk& c : sChunks) {
        c.alive = false;
    }
    for (Scar& sc : sScars) {
        sc.alive = false;
    }
}

void AddScar(Vec3f pos, f32 radius) {
    for (Scar& sc : sScars) {
        if (!sc.alive) {
            sc.pos = pos;
            sc.radius = radius;
            sc.yaw = (s16)Rand(-32000.0f, 32000.0f);
            sc.alive = true;
            return;
        }
    }
}

// Tears a piece of ground out of the field somewhere between rMin and rMax from Link.
void SpawnChunk(PlayState* play, s32 f, f32 rMin, f32 rMax, f32 sizeMin, f32 sizeMax, s32 duration) {
    for (Chunk& c : sChunks) {
        if (c.alive) {
            continue;
        }
        f32 a = Rand(0.0f, 2.0f * (f32)M_PI);
        f32 r = Rand(rMin, rMax);
        f32 x = sOrigin.x + cosf(a) * r, z = sOrigin.z + sinf(a) * r;
        f32 y;
        if (!FloorAt(play, x, z, sOrigin.y + 3000.0f, &y)) {
            return;
        }
        f32 size = Rand(sizeMin, sizeMax);
        c.start = V(x, y, z);
        c.pos = c.start;
        c.size = V(size * Rand(0.8f, 1.3f), size * Rand(0.6f, 1.0f), size * Rand(0.8f, 1.3f));
        c.rot = { 0, (s16)Rand(-32000.0f, 32000.0f), 0 };
        c.spin = { (s16)Rand(-0x500, 0x500), (s16)Rand(-0x300, 0x300), (s16)Rand(-0x500, 0x500) };
        c.startFrame = f;
        c.duration = duration + (s32)Rand(-20.0f, 30.0f);
        c.lift = Rand(500.0f, 1400.0f);
        c.stone = false;
        c.alive = true;
        AddScar(V(x, y + 2.0f, z), size * 0.75f);
        return;
    }
}

// Breaks a block off the Castle Town wall behind Link's arrival point (the castle itself is not in this map).
void SpawnWallBlock(s32 f) {
    for (Chunk& c : sChunks) {
        if (c.alive) {
            continue;
        }
        f32 side = Rand(-900.0f, 900.0f);
        f32 up = Rand(60.0f, 650.0f);
        c.start = V(sSpawnPos.x - sToHole.x * 260.0f + sRight.x * side, sSpawnPos.y + up,
                    sSpawnPos.z - sToHole.z * 260.0f + sRight.z * side);
        c.pos = c.start;
        f32 size = Rand(60.0f, 180.0f);
        c.size = V(size * Rand(0.8f, 1.4f), size * Rand(0.5f, 0.9f), size * Rand(0.6f, 1.0f));
        c.rot = { 0, (s16)Rand(-32000.0f, 32000.0f), 0 };
        c.spin = { (s16)Rand(-0x500, 0x500), (s16)Rand(-0x300, 0x300), (s16)Rand(-0x500, 0x500) };
        c.startFrame = f;
        c.duration = 150 + (s32)Rand(-20.0f, 30.0f);
        c.lift = Rand(300.0f, 900.0f);
        c.stone = true;
        c.alive = true;
        return;
    }
}

constexpr s32 kChunkShake = 18; // frames a piece shakes before it breaks loose

void UpdateChunks(s32 f) {
    f32 holeRadius = HoleScale(f) * 100.0f;
    for (Chunk& c : sChunks) {
        if (!c.alive) {
            continue;
        }
        s32 age = f - c.startFrame;
        if (age < kChunkShake) {
            // It cracks and shakes in place, rising a little out of the ground.
            f32 k = (f32)age / kChunkShake;
            c.pos = V(c.start.x + Rand(-3.0f, 3.0f), c.start.y + c.size.y * 0.25f * k, c.start.z + Rand(-3.0f, 3.0f));
            continue;
        }
        f32 t = Linear(age - kChunkShake, 0, c.duration);
        Vec3f lift = Add(LerpV(c.start, sHolePos, 0.3f), V(0.0f, c.lift, 0.0f));
        c.pos = Bezier(Add(c.start, V(0.0f, c.size.y * 0.25f, 0.0f)), lift, sHolePos, t * t);
        c.rot.x += c.spin.x;
        c.rot.y += c.spin.y;
        c.rot.z += c.spin.z;
        Vec3f d = V(sHolePos.x - c.pos.x, sHolePos.y - c.pos.y, sHolePos.z - c.pos.z);
        if (t >= 1.0f || Length(d) < holeRadius * 1.2f) {
            c.alive = false;
        }
    }
}

// Size multiplier of a piece as it nears the hole.
f32 ChunkShrink(const Chunk& c) {
    f32 holeRadius = HoleScale(sFrame) * 100.0f;
    Vec3f d = V(sHolePos.x - c.pos.x, sHolePos.y - c.pos.y, sHolePos.z - c.pos.z);
    f32 dist = Length(d);
    return Clamp01((dist - holeRadius * 1.2f) / (holeRadius * 1.5f + 1.0f));
}

// ---------------------------------------------------------------- the cinematic

void ForceNight() {
    if (!sNightSaved) {
        sSavedDayTime = gSaveContext.dayTime;
        sNightSaved = true;
    }
    gSaveContext.dayTime = kNightTime;
    gSaveContext.skyboxTime = kNightTime;
}

void RestoreDayTime() {
    if (sNightSaved) {
        gSaveContext.dayTime = sSavedDayTime;
        gSaveContext.skyboxTime = sSavedDayTime;
    }
}

// Lays a flat mesh (drawn with Orient::Flat at `at`, `scale`, `roll`) over the real ground: each corner gets the height
// of the floor under it, so the crack follows the slope and Link, standing on it, hides it like any ground.
void FitToGround(PlayState* play, const std::vector<Vtx>& in, std::vector<Vtx>& out, Vec3f at, f32 scale, f32 roll,
                 f32 lift) {
    out = in;
    f32 c = cosf(roll), sn = sinf(roll);
    for (Vtx& v : out) {
        f32 x = v.v.ob[0], y = v.v.ob[1];
        // Same order as DrawMesh: scale, turn around Z, then lie flat (local y goes to -z, local z goes up).
        f32 xr = (x * c - y * sn) * scale, yr = (x * sn + y * c) * scale;
        f32 floorY;
        if (!FloorAt(play, at.x + xr, at.z - yr, at.y + 200.0f, &floorY) || fabsf(floorY - at.y) > 120.0f) {
            floorY = at.y;
        }
        f32 z = (floorY + lift - at.y) / scale;
        v.v.ob[2] = (s16)std::clamp(z, -32000.0f, 32000.0f);
    }
}

// Puts the cinematic's origin, hole and crack in the field. Runs at the start, and again when the tour comes back.
void PlaceInField(PlayState* play) {
    Player* player = GET_PLAYER(play);
    sYawStart = player->actor.shape.rot.y;
    // Link arrives in front of the Castle Town wall, facing the field. The wall hid the hole and Link in the low shots,
    // so he is moved out into the open field and the hole opens over the field, in front of him.
    Vec3f forward = V(Math_SinS(sYawStart), 0.0f, Math_CosS(sYawStart));
    sToHole = forward;
    sRight = V(sToHole.z, 0.0f, -sToHole.x);
    sOrigin = player->actor.world.pos;
    sSpawnPos = sOrigin;
    for (f32 step = 1300.0f; step >= 300.0f; step -= 200.0f) {
        f32 x = sOrigin.x + forward.x * step, z = sOrigin.z + forward.z * step, y;
        if (FloorAt(play, x, z, sOrigin.y + 1500.0f, &y) && fabsf(y - sSpawnPos.y) < 400.0f) {
            SPDLOG_INFO("[DOOM] moved {:.0f} units into the field", step);
            sOrigin = V(x, y, z);
            player->actor.world.pos = sOrigin;
            player->actor.prevPos = sOrigin;
            player->actor.home.pos = sOrigin;
            break;
        }
    }
    // Signposts stood in the middle of the shots: take them out of the scene (they come back when the map reloads).
    for (Actor* a = play->actorCtx.actorLists[ACTORCAT_PROP].head; a != nullptr; a = a->next) {
        if (a->id == ACTOR_EN_KANBAN && Math_Vec3f_DistXYZ(&a->world.pos, &sOrigin) < 2500.0f) {
            Actor_Kill(a);
        }
    }
    sHolePos = Around(3200.0f, 0.0f, 2100.0f);
    // It is night during the cinematic: no Stalchildren coming out of the ground around Link.
    for (s32 cat = 0; cat < ACTORCAT_MAX; cat++) {
        for (Actor* a = play->actorCtx.actorLists[cat].head; a != nullptr; a = a->next) {
            if (a->id == ACTOR_EN_ENCOUNT1 || a->id == ACTOR_EN_SKB) {
                Actor_Kill(a);
            }
        }
    }
    sCrackPos = Around(42.0f, 4.0f, 0.0f);
    {
        f32 floorY;
        if (FloorAt(play, sCrackPos.x, sCrackPos.z, sCrackPos.y + 200.0f, &floorY)) {
            sCrackPos.y = floorY;
        }
    }
    BuildStaticMeshes();
    FitToGround(play, sCrackVtx, sCrackGroundVtx, Add(sCrackPos, V(0.0f, 2.0f, 0.0f)), 0.5f, 0.3f, 2.5f);
    FitToGround(play, sCrackGlowVtx, sCrackGlowGroundVtx, Add(sCrackPos, V(0.0f, 1.5f, 0.0f)), 0.55f, 0.0f, 1.5f);
    sOrbPos = Add(sCrackPos, V(0.0f, 2.0f, 0.0f));
    sFlyers.clear();
    ClearParticles();
    ClearChunks();
}

// Freezes Link and the game, and gives the picture to the cinematic's own camera, in the scene that is loaded now.
void TakeControl(PlayState* play) {
    sCsAction = -1;
    SetLinkCsAction(play, PLAYER_CSACTION_1);
    sCamId = Play_CreateSubCamera(play);
    Play_ChangeCameraStatus(play, CAM_ID_MAIN, CAM_STAT_WAIT);
    Play_ChangeCameraStatus(play, sCamId, CAM_STAT_ACTIVE);
    Letterbox_SetSizeTarget(32);
    Interface_ChangeHudVisibilityMode(HUD_VISIBILITY_NOTHING);
    SEQCMD_STOP_SEQUENCE(SEQ_PLAYER_BGM_MAIN, 1);
    SEQCMD_STOP_SEQUENCE(SEQ_PLAYER_BGM_SUB, 1);
}

void BeginCinematic(PlayState* play) {
    Player* player = GET_PLAYER(play);
    PlaceInField(play);
    sEyeH = LINK_IS_ADULT ? 50.0f : 34.0f;
    sLinkBaseScale = player->actor.scale.x;
    sLinkScale = sLinkBaseScale;
    sLinkHeld = false;
    sLinkTurned = false;
    sLinkRotX = 0;
    sLinkRotZ = 0;
    sTourIndex = 0;
    sTourDone = false;
    sHoleScaleOverride = -1.0f;
    TakeControl(play);

    std::lock_guard<std::mutex> lock(sStartMutex);
    std::string name = Sanitize(sSummoner);
    sNameText = name.empty() ? "" : "invocado por " + name;
    // The final text names whoever caused it all: the viewer who sent the gift, or "Test" from the menu button.
    sFinalName = name;
    sFinalText = name.empty() ? "Tu partida ha dejado de existir." : "ha hecho que tu partida deje de existir.";
    sOnEnd = sPendingEnd;
    sFrame = 0;
}

// Camera for each shot of the script.
void UpdateCamera(PlayState* play, s32 f) {
    Vec3f linkHead = Add(sLinkPos, V(0.0f, sEyeH, 0.0f));
    if (f < kWarn) { // 2. calm: wide shot from the field, Link alone with the castle behind him, slow push in
        f32 t = Progress(f, 0, kWarn);
        SetCamera(play, Around(0.0f, 0.0f, sEyeH), Around(Lerp(620.0f, 430.0f, t), 120.0f, Lerp(190.0f, 130.0f, t)),
                  55.0f);
    } else if (f < kCrack) { // 3. the warning: medium shot from the side
        f32 t = Progress(f, kWarn, kCrack);
        SetCamera(play, Around(0.0f, 0.0f, sEyeH - 10.0f), Around(Lerp(-80.0f, -40.0f, t), 190.0f, 55.0f), 50.0f);
    } else if (f < kSlow) { // 4. the crack: at ground level beyond the crack, Link in the background
        f32 t = Progress(f, kCrack, kSlow);
        SetCamera(play, Add(sCrackPos, V(0.0f, 6.0f, 0.0f)),
                  Around(Lerp(200.0f, 160.0f, t), 70.0f, Lerp(110.0f, 85.0f, t)), 50.0f);
    } else if (f < kAscent) { // 5. slow motion: close-up of Link's face, the particle in front of it
        // Close, three quarters from the front and to his side, like when Navi talks to Link: his face and the
        // particle rising in front of it are both in the shot.
        f32 t = Progress(f, kSlow, kAscent);
        Vec3f at = LerpV(Around(0.0f, 0.0f, sEyeH + 4.0f), sOrbPos, 0.45f);
        SetCamera(play, at, Around(Lerp(70.0f, 62.0f, t), Lerp(-62.0f, -55.0f, t), sEyeH + Lerp(14.0f, 22.0f, t)),
                  45.0f);
    } else if (f < kBirth) { // 6. the ascent: follow the particle up into the sky
        SetCamera(play, sOrbPos, Around(-220.0f, 40.0f, 45.0f), 60.0f);
    } else if (f < kSky) { // 7. the birth: low angle from behind Link looking at the sky
        f32 t = Progress(f, kBirth, kSky);
        SetCamera(play, LerpV(linkHead, sHolePos, Lerp(0.55f, 0.62f, t)), Around(-150.0f, 25.0f, 18.0f), 62.0f);
    } else if (f < kSuck) { // 8. the sky dies: slow orbit around Link
        f32 t = Progress(f, kSky, kSuck);
        f32 a = Lerp(-2.2f, -0.6f, t);
        Vec3f eye = Around(cosf(a) * 330.0f, sinf(a) * 330.0f, Lerp(70.0f, 110.0f, t));
        SetCamera(play, LerpV(linkHead, sHolePos, 0.35f), eye, 65.0f);
    } else if (f < kResist) { // 9. the suction: three short shots of things being torn off
        if (f < kSuck + 70) {
            SetCamera(play, Around(600.0f, 300.0f, 300.0f), Around(-300.0f, -500.0f, 40.0f), 70.0f);
        } else if (f < kSuck + 140) { // the Castle Town wall breaks apart block by block
            f32 t = Linear(f, kSuck + 70, kSuck + 140);
            Vec3f wall = V(sSpawnPos.x - sToHole.x * 260.0f, sSpawnPos.y + Lerp(200.0f, 420.0f, t),
                           sSpawnPos.z - sToHole.z * 260.0f);
            SetCamera(play, wall, Around(260.0f, Lerp(380.0f, 300.0f, t), 60.0f), 72.0f);
        } else {
            SetCamera(play, LerpV(linkHead, sHolePos, 0.5f), Around(-260.0f, -60.0f, 60.0f), 66.0f);
        }
    } else if (f < kDrag) { // 10. Link resists: from his side, with the hole and its golden light in the shot
        Vec3f eye = Add(sLinkPos, Add(Add(Mul(sRight, 230.0f), Mul(sToHole, -70.0f)), V(0.0f, 40.0f, 0.0f)));
        SetCamera(play, LerpV(linkHead, sHolePos, 0.12f), eye, 58.0f);
    } else if (f < kFar) { // 11. Link is dragged: follow him from behind until the light swallows him
        f32 t = Linear(f, kDrag, kGone);
        Vec3f behind = Add(sDragStart, Add(Mul(sToHole, -260.0f), V(0.0f, 70.0f, 0.0f)));
        Vec3f chase = LerpV(behind, LerpV(sDragStart, sHolePos, 0.55f), t * t * 0.8f);
        SetCamera(play, f < kGone ? sLinkPos : sHolePos, chase, Lerp(60.0f, 75.0f, t));
    } else if (f < kFinal) { // 12. from far away: rise very high over the field
        f32 t = Progress(f, kFar, kFinal);
        Vec3f eye = Around(Lerp(-1600.0f, -4600.0f, t), Lerp(400.0f, 900.0f, t), Lerp(1800.0f, 6200.0f, t));
        SetCamera(play, LerpV(sOrigin, sHolePos, Lerp(0.45f, 0.8f, t)), eye, 70.0f);
    } else { // 13. the end: the camera dives into the hole, faster and faster, turning, until all is black
        Vec3f farEye = Around(-4600.0f, 900.0f, 6200.0f);
        Vec3f lastAt = LerpV(sOrigin, sHolePos, 0.8f);
        Vec3f at = LerpV(lastAt, sHolePos, Progress(f, kFinal, kFinal + 25));
        Vec3f away = V(farEye.x - sHolePos.x, farEye.y - sHolePos.y, farEye.z - sHolePos.z);
        f32 dist = Length(away);
        // It stops just in front of the center, well inside the black sphere, so the screen is all black.
        f32 stop = HoleScale(f) * 100.0f * 0.3f;
        Vec3f stopEye = Add(sHolePos, Mul(away, stop / dist));
        f32 t = Linear(f, kFinal + 10, kVoid - 15);
        Vec3f eye = LerpV(farEye, stopEye, t * t * t);
        SetCameraRolled(play, at, eye, Lerp(70.0f, 100.0f, t * t), 1.5f * (f32)M_PI * t * t);
    }
}

void UpdateLink(PlayState* play, s32 f) {
    Player* player = GET_PLAYER(play);
    if (f < kWarn) {
        sLinkPos = player->actor.world.pos;
        return;
    }
    // Link keeps facing the hole while he looks around.
    sLinkTurned = true;
    sLinkYaw = sYawStart;
    if (f < kResist) {
        sLinkPos = player->actor.world.pos;
        sDragStart = sLinkPos;
        return;
    }
    sLinkHeld = true;
    if (f < kDrag) {
        // Pulled toward the hole, he digs his heels in and slides; his feet leave the ground at the end.
        f32 slide = 70.0f * Progress(f, kResist, kDrag);
        f32 lift = 0.0f;
        f32 shake = 2.5f * sinf((f32)f * 2.1f);
        sLinkPos = Add(Around(slide, shake, lift), V(0.0f, 0.0f, 0.0f));
        sDragStart = sLinkPos;
        return;
    }
    // Torn off the ground, he flies spinning along a curve into the disc and shrinks into the light.
    f32 t = powf(Linear(f, kDrag, kGone), 1.7f);
    Vec3f control = Add(sDragStart, Add(Mul(sToHole, 700.0f), V(0.0f, 800.0f, 0.0f)));
    sLinkPos = Bezier(sDragStart, control, sHolePos, t);
    sLinkRotX += 0x1300;
    sLinkRotZ += 0x0700;
    sLinkScale = sLinkBaseScale * (1.0f - Smooth(0.55f, 1.0f, t));
    if (sLinkScale < 0.0001f) {
        sLinkScale = 0.0001f;
    }
}

void UpdateLinkActions(PlayState* play, s32 f) {
    if (f == kWarn + 20) {
        SetLinkCsAction(play, PLAYER_CSACTION_81); // looks around
    } else if (f == kCrack + 10) {
        SetLinkCsAction(play, PLAYER_CSACTION_5); // startled
    } else if (f == kAscent + 10) {
        SetLinkCsAction(play, PLAYER_CSACTION_79); // looks up
    } else if (f == kResist) {
        SetLinkCsAction(play, PLAYER_CSACTION_74); // braces, arms up
    } else if (f == kDrag) {
        SetLinkCsAction(play, PLAYER_CSACTION_86); // thrown back
    }
}

void UpdateSound(PlayState* play, s32 f) {
    Player* player = GET_PLAYER(play);
    if (f == kWarn) {
        StartQuake(play, 1, kCrack - kWarn + 30);
        PlaySfx(NA_SE_EV_BLOCKSINK_GANON, 0.7f);
    }
    if (f == kCrack) {
        PlaySfx(NA_SE_EV_GROUND_GATE_OPEN);
        PlaySfx(NA_SE_EV_FALL_DOWN_DIRT);
    }
    // Heartbeat during the slow motion; everything else falls silent.
    if (f >= kSlow && f < kAscent && (f - kSlow) % 18 == 0) {
        PlaySfx(NA_SE_EV_STONE_BOUND, 0.8f);
    }
    if (f == kName) {
        PlaySfx(NA_SE_EV_FANTOM_WARP_L);
    }
    if (f == kAscent) {
        PlaySfx(NA_SE_EV_WARP_HOLE);
    }
    if (f == kBirth) {
        PlaySfx(NA_SE_IT_BOMB_EXPLOSION);
        PlaySfx(NA_SE_EV_LIGHTNING);
        StartQuake(play, 4, kSuck - kBirth);
    }
    if (f == kBirth + 25) {
        PlaySfx(NA_SE_EN_GANON_LAUGH);
    }
    if (f == kSuck) {
        StartQuake(play, 8, kGone - kSuck);
    }
    // The scream starts the very moment Link leaves the ground.
    if (f == kDrag && player != nullptr) {
        PlaySfx(LINK_IS_ADULT ? NA_SE_VO_LI_FALL_L : NA_SE_VO_LI_FALL_L_KID);
    }
    if (f == kFar) {
        StartQuake(play, 3, kFinal - kFar);
        PlaySfx(NA_SE_EV_EARTHQUAKE_LAST);
    }
    // Rumble from the warning on, wind once the sky dies; both cut dead when Link disappears.
    bool rumble = (f >= kWarn && f < kSlow) || (f >= kBirth && f < kGone) || (f >= kFar + 10 && f < kFinal);
    if (rumble) {
        PlaySfx(NA_SE_EV_EARTHQUAKE, f >= kFar ? 0.6f : 1.0f);
    }
    if (f >= kSky && f < kGone) {
        PlaySfx(NA_SE_EV_WIND_TRAP, 0.4f + 0.6f * Progress(f, kSky, kSuck));
    }
}

// Darkness of the dead sky, fade of the land into the cosmic fog, and the hole's golden light.
void ApplyEnv(PlayState* play, f32 dark, f32 dissolve, f32 golden) {
    // The scene is simply at night (ForceNight): no colour filter over it. The land only loses a little light as
    // the hole grows, and the hole's golden light falls on Link while he resists.
    static const f32 kGold[3] = { 1.0f, 0.65f, 0.15f };
    for (s32 i = 0; i < 3; i++) {
        play->envCtx.adjAmbientColor[i] = (s16)(-25.0f * dark - 20.0f * dissolve + 110.0f * golden * kGold[i]);
        play->envCtx.adjLight1Color[i] = (s16)(-30.0f * dark - 20.0f * dissolve + 190.0f * golden * kGold[i]);
        play->envCtx.adjFogColor[i] = 0;
    }
    play->envCtx.adjFogNear = 0;
    play->envCtx.fillScreen = false;
}

void SpawnRealProp(PlayState* play, s32 f, f32 fwdMin, f32 fwdMax, f32 side);

void UpdateWorld(PlayState* play, s32 f) {
    // The sky goes dark and purple; later the land fades into the cosmic fog.
    f32 dark = Progress(f, kBirth, kSuck);
    f32 dissolve = Progress(f, kFar, kFinal);
    // While Link resists and is dragged, the hole's golden light falls on him so he can be seen.
    f32 golden = Progress(f, kResist - 30, kResist + 10) * (1.0f - Progress(f, kGone, kFar));
    ForceNight();
    ApplyEnv(play, dark, dissolve, golden);

    // Debris and actors.
    // Hyrule breaks into pieces: the ground cracks, pieces of earth tear loose and fly into the hole, leaving black
    // scars; debris and actors go with them.
    if (f >= kSuck && f < kFar) {
        SpawnParticles(f < kResist ? 6 : 3, sOrigin, 150.0f, 1700.0f, 1.0f);
        if ((f - kSuck) % 6 == 0) {
            GrabActors(play, f, 2, 2500.0f);
        }
        if ((f - kSuck) % 4 == 0) {
            SpawnChunk(play, f, 250.0f, 1800.0f, 50.0f, 170.0f, 110);
        }
        if ((f - kSuck) % 5 == 2) {
            SpawnRealProp(play, f, -1200.0f, 1500.0f, 1500.0f);
        }
        if (f >= kSuck + 50 && (f - kSuck) % 2 == 0) {
            SpawnWallBlock(f);
        }
    } else if (f >= kFar && f < kFinal - 40) {
        SpawnParticles(9, sOrigin, 600.0f, 5000.0f, 3.5f);
        if ((f - kFar) % 4 == 0) {
            GrabActors(play, f, 3, 9000.0f);
        }
        if ((f - kFar) % 2 == 0) {
            SpawnChunk(play, f, 700.0f, 6500.0f, 250.0f, 900.0f, 170);
        }
        if ((f - kFar) % 5 == 0) {
            SpawnWallBlock(f);
        }
    }
    UpdateParticles(f);
    UpdateFlyers(play, f);
    UpdateChunks(f);
}

void UpdateCinematic(PlayState* play) {
    s32 f = sFrame;
    UpdateLink(play, f);
    UpdateLinkActions(play, f);
    if (f < kVoid) {
        UpdateCamera(play, f);
    }
    // The particle: peeks out of the crack, rises slowly in front of Link, then shoots up to the hole.
    // The particle comes out of the crack beside Link and rises slowly next to his face, then shoots up to the sky.
    if (f >= kSlow && f < kAscent) {
        sOrbPos = Add(sCrackPos, V(0.0f, Lerp(4.0f, sEyeH + 6.0f, Linear(f, kSlow, kAscent)), 0.0f));
    } else if (f >= kAscent && f < kBirth) {
        f32 t = Linear(f, kAscent, kBirth);
        sOrbPos = LerpV(Add(sCrackPos, V(0.0f, sEyeH + 6.0f, 0.0f)), sHolePos, t * t);
    }
    UpdateSound(play, f);
    UpdateWorld(play, f);
    if (f == kGone) {
        StopQuake();
    }
    sFrame++;
}

// ---------------------------------------------------------------- the tour: Market, Kakariko, Hyrule Castle

// Breaks a piece off a house, wall or roof in front of the camera; it rests on whatever is below, roofs included.
void SpawnBuildingBlock(PlayState* play, s32 f, const TourStop& st) {
    for (Chunk& c : sChunks) {
        if (c.alive) {
            continue;
        }
        f32 fwd = Rand(st.blockForwardMin, st.blockForwardMax);
        f32 side = Rand(-st.blockSide, st.blockSide);
        f32 x = sOrigin.x + sToHole.x * fwd + sRight.x * side;
        f32 z = sOrigin.z + sToHole.z * fwd + sRight.z * side;
        f32 y;
        if (!FloorAt(play, x, z, sOrigin.y + 3000.0f, &y)) {
            y = sOrigin.y;
        }
        c.start = V(x, y + Rand(st.blockUpMin, st.blockUpMax), z);
        c.pos = c.start;
        f32 size = Rand(st.blockSizeMin, st.blockSizeMax);
        c.size = V(size * Rand(0.8f, 1.4f), size * Rand(0.5f, 0.9f), size * Rand(0.6f, 1.0f));
        c.rot = { 0, (s16)Rand(-32000.0f, 32000.0f), 0 };
        c.spin = { (s16)Rand(-0x500, 0x500), (s16)Rand(-0x300, 0x300), (s16)Rand(-0x500, 0x500) };
        c.startFrame = f;
        c.duration = 90 + (s32)Rand(-15.0f, 25.0f);
        c.lift = Rand(200.0f, 700.0f);
        c.stone = true;
        c.alive = true;
        return;
    }
}

// Real rocks and bushes of the game, torn out and thrown into the hole (only where the scene has them loaded;
// otherwise nothing spawns and the stone blocks do the job).
void SpawnRealProp(PlayState* play, s32 f, f32 fwdMin, f32 fwdMax, f32 side) {
    static const s16 kProps[] = { ACTOR_EN_ISHI, ACTOR_EN_KUSA, ACTOR_OBJ_TSUBO };
    f32 fwd = Rand(fwdMin, fwdMax);
    f32 sd = Rand(-side, side);
    f32 x = sOrigin.x + sToHole.x * fwd + sRight.x * sd;
    f32 z = sOrigin.z + sToHole.z * fwd + sRight.z * sd;
    f32 y;
    if (!FloorAt(play, x, z, sOrigin.y + 1500.0f, &y)) {
        return;
    }
    s16 id = kProps[(s32)Rand(0.0f, 2.99f)];
    Actor* a = Actor_Spawn(&play->actorCtx, play, id, x, y, z, 0, (s16)Rand(-32000.0f, 32000.0f), 0, 0);
    if (a == nullptr) {
        return;
    }
    Flyer fl;
    fl.actor = a;
    fl.start = V(x, y, z);
    fl.scale = a->scale;
    fl.startFrame = f + (s32)Rand(4.0f, 14.0f);
    fl.duration = (s32)Rand(60.0f, 100.0f);
    fl.spinX = (s16)Rand(-0x900, 0x900);
    fl.spinZ = (s16)Rand(-0x900, 0x900);
    sFlyers.push_back(fl);
}

// Keeps the hole inside the open space of the place: in a cave it would hide behind the rock, so it is moved in front
// of the first wall or ceiling between the camera and where it should hang, and made smaller to fit.
void PlaceTourHole(PlayState* play, const TourStop& st) {
    Vec3f from = Around(0.0f, 0.0f, st.eyeUpFrom);
    Vec3f want = Around(st.holeForward, 0.0f, st.holeUp);
    Vec3f hit;
    CollisionPoly* poly = nullptr;
    s32 bgId = 0;
    sHolePos = want;
    sTourScaleFit = 1.0f;
    if (BgCheck_EntityLineTest1(&play->colCtx, &from, &want, &hit, &poly, true, true, true, true, &bgId)) {
        Vec3f d = V(want.x - from.x, want.y - from.y, want.z - from.z);
        f32 full = Length(d);
        Vec3f h = V(hit.x - from.x, hit.y - from.y, hit.z - from.z);
        f32 k = Clamp01(Length(h) * 0.7f / (full + 0.001f));
        sHolePos = LerpV(from, want, k);
        sTourScaleFit = std::max(0.35f, k);
        SPDLOG_INFO("[DOOM] tour: hole moved in front of the walls of {} ({:.0f}%)", st.name, k * 100.0f);
    }
}

// Starts the load of the next place of the tour, or of the field once all of them were seen.
void WarpToNextStop(PlayState* play) {
    // The camera stays as it is under the white fade; the scene change takes it away.
    StopQuake();
    // The place loads with the player's own time of day (so its people are there), and turns to night on arrival.
    RestoreDayTime();
    sArrived = false;
    sTourWait = 0;
    if (sTourIndex < kTourCount) {
        SPDLOG_INFO("[DOOM] tour: going to {}", kTourStops[sTourIndex].name);
        sState = DoomState::TourWarp;
        Warp(play, kTourStops[sTourIndex].entrance, TRANS_TYPE_FADE_WHITE_FAST);
    } else {
        SPDLOG_INFO("[DOOM] tour finished, back to Hyrule Field");
        sState = DoomState::ReturnWarp;
        Warp(play, ENTR_HYRULE_FIELD_PAST_BRIDGE_SPAWN, TRANS_TYPE_FADE_WHITE_FAST);
    }
}

// The place has loaded: the hole hangs over it, Link (already swallowed) stays hidden at the spawn point, behind the
// camera.
void StartTourStop(PlayState* play) {
    Player* player = GET_PLAYER(play);
    const TourStop& st = kTourStops[sTourIndex];
    s16 yaw = player->actor.shape.rot.y;
    sToHole = V(Math_SinS(yaw), 0.0f, Math_CosS(yaw));
    sRight = V(sToHole.z, 0.0f, -sToHole.x);
    sOrigin = player->actor.world.pos;
    sSpawnPos = sOrigin;
    ForceNight();
    PlaceTourHole(play, st);
    sFlyers.clear();
    ClearParticles();
    ClearChunks();
    TakeControl(play);
    sLinkHeld = true;
    sLinkTurned = false;
    sLinkPos = sOrigin;
    sLinkScale = 0.0001f;
    sLinkRotX = 0;
    sLinkRotZ = 0;
    sTourFrame = 0;
    sFrame = kTourBase;
    sHoleScaleOverride = st.scaleFrom * sTourScaleFit;
    sState = DoomState::Tour;
    StartQuake(play, 6, kTourShot + 10);
    PlaySfx(NA_SE_EV_EARTHQUAKE_LAST);
    // Already full of debris when the white fades out.
    for (s32 i = 0; i < 30; i++) {
        SpawnParticles(8, sOrigin, 200.0f, 1600.0f, 1.2f);
    }
}

void UpdateTour(PlayState* play) {
    const TourStop& st = kTourStops[sTourIndex];
    s32 tf = sTourFrame;
    f32 t = Linear(tf, 0, kTourShot);
    s32 f = kTourBase + tf;
    sFrame = f;
    sHoleScaleOverride = Lerp(st.scaleFrom, st.scaleTo, t) * sTourScaleFit;
    ForceNight();
    // Wide shot over the place from just in front of Link's spawn, pushing in and tilting up toward the hole.
    Vec3f eye = Around(Lerp(80.0f, 260.0f, t), Lerp(60.0f, -60.0f, t), Lerp(st.eyeUpFrom, st.eyeUpTo, t));
    Vec3f at = LerpV(Around(st.lookForward, 0.0f, st.lookUp), sHolePos, Lerp(0.25f, 0.5f, t));
    SetCamera(play, at, eye, 72.0f);
    ApplyEnv(play, 1.0f, 0.25f * t, 0.0f);
    // People fly first, in front of the camera; then real rocks, bushes and pots, the ground and pieces of the
    // buildings.
    SpawnParticles(5, sOrigin, 150.0f, 1600.0f, 1.0f);
    if (tf % 3 == 0) {
        GrabActors(play, f, tf < 70 ? 2 : 1, 4000.0f, true);
    }
    if (tf % 3 == 1) {
        SpawnRealProp(play, f, st.blockForwardMin * 0.5f, st.blockForwardMax * 0.7f, st.blockSide);
    }
    if (tf % 6 == 0) {
        SpawnChunk(play, f, 200.0f, 1500.0f, 40.0f, 130.0f, 100);
    }
    if (tf % 4 == 0) {
        SpawnBuildingBlock(play, f, st);
    }
    PlaySfx(NA_SE_EV_EARTHQUAKE);
    PlaySfx(NA_SE_EV_WIND_TRAP, 0.8f);
    if (tf == 20 && sTourIndex == kTourCount - 1) {
        PlaySfx(NA_SE_EN_GANON_LAUGH);
    }
    UpdateParticles(f);
    UpdateFlyers(play, f);
    UpdateChunks(f);
    sTourFrame++;
    if (sTourFrame >= kTourShot) {
        sTourIndex++;
        WarpToNextStop(play);
    }
}

// Back in the field after the tour: Link is gone, the aerial shot and the end follow.
void ResumeInField(PlayState* play) {
    PlaceInField(play);
    TakeControl(play);
    sHoleScaleOverride = -1.0f;
    sLinkHeld = true;
    sLinkTurned = false;
    sLinkPos = sHolePos;
    sLinkScale = 0.0001f;
    sTourDone = true;
    sFrame = kFar;
    sState = DoomState::Cinematic;
}

// Keeps Link where the cinematic wants him after his own update has run.
void DoomOnPlayerUpdate() {
    PlayState* play = gPlayState;
    DoomState state = sState;
    bool leaving = (state == DoomState::TourWarp || state == DoomState::ReturnWarp) && !sArrived;
    if (play == nullptr || !(state == DoomState::Cinematic || state == DoomState::Tour || leaving)) {
        return;
    }
    Player* player = GET_PLAYER(play);
    if (player == nullptr) {
        return;
    }
    if (sLinkTurned) {
        player->actor.shape.rot.y = sLinkYaw;
        player->actor.world.rot.y = sLinkYaw;
    }
    if (sLinkHeld) {
        player->actor.world.pos = sLinkPos;
        player->actor.velocity = V(0.0f, 0.0f, 0.0f);
        player->actor.speedXZ = 0.0f;
        player->actor.shape.rot.x = sLinkRotX;
        player->actor.shape.rot.z = sLinkRotZ;
        player->actor.scale = V(sLinkScale, sLinkScale, sLinkScale);
    }
}

} // namespace

namespace {

// Pieces of ground are solid: drawn opaque with depth, so they hide each other and anything behind them.
void DrawChunks(Gfx*& dl, PlayState* play) {
    bool any = false;
    for (const Chunk& c : sChunks) {
        any = any || c.alive;
    }
    if (any) {
        gDPPipeSync(dl++);
        gDPSetRenderMode(dl++, G_RM_ZB_OPA_SURF, G_RM_ZB_OPA_SURF2);
        gDPSetCombineLERP(dl++, SHADE, 0, PRIMITIVE, 0, 0, 0, 0, SHADE, SHADE, 0, PRIMITIVE, 0, 0, 0, 0, SHADE);
        gDPSetPrimColor(dl++, 0, 0, 150, 138, 128, 255); // dimmed: night
        for (s32 i = 0; i < kMaxChunks; i++) {
            const Chunk& c = sChunks[i];
            if (!c.alive) {
                continue;
            }
            f32 k = ChunkShrink(c) / 100.0f;
            if (k <= 0.0f) {
                continue;
            }
            ::FrameInterpolation_RecordOpenChild(&sChunks, i);
            Matrix_Translate(c.pos.x, c.pos.y, c.pos.z, MTXMODE_NEW);
            Matrix_RotateZYX(c.rot.x, c.rot.y, c.rot.z, MTXMODE_APPLY);
            Matrix_Scale(c.size.x * k, c.size.y * k, c.size.z * k, MTXMODE_APPLY);
            gSPMatrix(dl++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
            std::vector<Vtx>& mesh = c.stone ? sStoneVtx : sChunkVtx;
            for (size_t v = 0; v + 3 < mesh.size(); v += 4) {
                gSPVertex(dl++, (uintptr_t)&mesh[v], 4, 0);
                gSP2Triangles(dl++, 0, 1, 2, 0, 0, 2, 3, 0);
            }
            ::FrameInterpolation_RecordCloseChild();
        }
    }
    gDPPipeSync(dl++);
    gDPSetRenderMode(dl++, G_RM_ZB_XLU_SURF, G_RM_ZB_XLU_SURF2);
    gDPSetCombineLERP(dl++, 0, 0, 0, SHADE, SHADE, 0, PRIMITIVE, 0, 0, 0, 0, SHADE, SHADE, 0, PRIMITIVE, 0);
    // The black scars left where the pieces were torn out.
    for (s32 i = 0; i < kMaxScars; i++) {
        const Scar& sc = sScars[i];
        if (sc.alive) {
            DrawMesh(dl, play, sScarVtx, sc.pos, sc.radius / 100.0f, sc.yaw * (f32)M_PI / 32768.0f, Orient::Flat, 255,
                     1000 + i);
        }
    }
}

} // namespace

// Outside the anonymous namespace: OPEN_DISPS declares the interpolation calls at block scope.
static void DrawCinematic() {
    PlayState* play = gPlayState;
    DoomState state = sState;
    // The hole stays on screen under the white fade while the next place loads.
    bool leaving = (state == DoomState::TourWarp || state == DoomState::ReturnWarp) && !sArrived;
    if (play == nullptr || (state != DoomState::Cinematic && state != DoomState::Tour && !leaving)) {
        return;
    }
    BuildStaticMeshes();
    s32 f = sFrame;
    f32 time = (f32)f;

    OPEN_DISPS(play->state.gfxCtx);
    Gfx* dl = POLY_XLU_DISP;
    gDPPipeSync(dl++);
    gDPSetCycleType(dl++, G_CYC_1CYCLE);
    gDPSetRenderMode(dl++, G_RM_ZB_XLU_SURF, G_RM_ZB_XLU_SURF2);
    gDPSetCombineLERP(dl++, 0, 0, 0, SHADE, SHADE, 0, PRIMITIVE, 0, 0, 0, 0, SHADE, SHADE, 0, PRIMITIVE, 0);
    gSPLoadGeometryMode(dl++, G_ZBUFFER | G_SHADE | G_SHADING_SMOOTH);

    // Solid pieces of ground and their scars first, then the hole behind everything, debris, and the hole's front.
    DrawChunks(dl, play);
    bool holeOn = f < kVoid;
    if (holeOn) {
        DrawHoleBack(dl, play, f);
    }
    // The crack on the ground: it spreads out from a dark pit, with violet light from inside. It stays open.
    if (f >= kCrack && state == DoomState::Cinematic) {
        f32 spread = Progress(f, kCrack, kCrack + 70);
        size_t quads = 40 + 2 * (size_t)((sCrackVtx.size() / 4 - 40) / 2 * spread);
        Vec3f at = Add(sCrackPos, V(0.0f, 1.5f, 0.0f));
        f32 glow = 0.5f + 0.15f * sinf(time * 0.6f);
        // Laid over the real ground and drawn with depth: Link, standing in front, hides it like any ground.
        (void)at;
        f32 glowIn = glow * Progress(f, kCrack, kCrack + 20);
        DrawMesh(dl, play, sCrackGlowGroundVtx, Add(sCrackPos, V(0.0f, 1.5f, 0.0f)), 0.55f, 0.0f, Orient::Flat,
                 ToU8(200.0f * Clamp01(glowIn * 1.5f)), 4);
        DrawMesh(dl, play, sCrackGroundVtx, Add(sCrackPos, V(0.0f, 2.0f, 0.0f)), 0.5f, 0.3f, Orient::Flat, 255, 0,
                 quads);
    }
    // The black particle, small, beside Link's face.
    if (f >= kCrack + 40 && f < kBirth) {
        f32 size = f < kAscent ? 0.07f * Progress(f, kCrack + 40, kSlow) : 0.07f + 0.3f * Linear(f, kAscent, kBirth);
        DrawMesh(dl, play, sOrbVtx, sOrbPos, size, 0.0f, Orient::Billboard, 255, 1);
    }
    // The flash when the hole is born.
    if (f >= kBirth && f < kBirth + 40) {
        f32 t = Linear(f, kBirth, kBirth + 40);
        DrawMesh(dl, play, sFlashVtx, sHolePos, 2.0f + 14.0f * t, 0.0f, Orient::Billboard, ToU8(255.0f * (1.0f - t)),
                 2);
    }
    // The light that swallows Link.
    if (f >= kGone - 25 && f < kGone + 20) {
        f32 t = Linear(f, kGone - 25, kGone + 20);
        DrawMesh(dl, play, sFlashVtx, sHolePos, HoleScale(f) * 1.6f, 0.0f, Orient::Billboard,
                 ToU8(200.0f * sinf(t * (f32)M_PI)), 3);
    }
    DrawParticles(dl, play);
    if (holeOn) {
        DrawHoleFront(dl, play, f);
    }
    POLY_XLU_DISP = dl;

    Gfx* o = OVERLAY_DISP;
    // Black screen at the end.
    f32 black = Progress(f, kVoid - 12, kVoid);
    if (black > 0.0f) {
        o = Gfx_SetupDL_57(o);
        gDPSetPrimColor(o++, 0, 0, 0, 0, 0, ToU8(255.0f * black));
        gDPSetAlphaDither(o++, G_AD_DISABLE);
        gDPSetColorDither(o++, G_CD_DISABLE);
        gDPFillWideRectangle(o++, OTRGetRectDimensionFromLeftEdge(0.0f), 0,
                             OTRGetRectDimensionFromRightEdge(SCREEN_WIDTH), SCREEN_HEIGHT);
    }
    // "DOOM / invocado por ..." during the slow motion.
    f32 show = Progress(f, kName, kName + 15) * (1.0f - Progress(f, kAscent - 20, kAscent));
    if (show > 0.0f) {
        SetupTextMode(o);
        u8 a = ToU8(255.0f * show);
        DrawTextShadowed(o, "DOOM", 144.0f, 3.0f, { 190, 90, 255, a });
        if (!sNameText.empty()) {
            DrawTextShadowed(o, sNameText, 193.0f, 1.0f, { 255, 255, 255, a });
        }
    }
    // The final text, read in silence.
    f32 last = Progress(f, kTextIn, kTextIn + 30) * (1.0f - Progress(f, kEnd - 25, kEnd - 5));
    if (last > 0.0f) {
        SetupTextMode(o);
        u8 a = ToU8(255.0f * last);
        if (sFinalName.empty()) {
            DrawTextShadowed(o, sFinalText, 112.0f, 0.9f, { 230, 220, 255, a });
        } else {
            // The name of whoever caused it, big and purple, and the sentence under it.
            DrawTextShadowed(o, sFinalName, 88.0f, 1.6f, { 190, 90, 255, a });
            DrawTextShadowed(o, sFinalText, 128.0f, 0.9f, { 230, 220, 255, a });
        }
    }
    OVERLAY_DISP = o;
    CLOSE_DISPS(play->state.gfxCtx);
}

namespace {

void RestoreHud() {
    Letterbox_SetSizeTarget(0);
    Interface_ChangeHudVisibilityMode(HUD_VISIBILITY_ALL);
}

void ResetCinematicState() {
    StopQuake();
    sCamId = CAM_ID_NONE;
    sLinkHeld = false;
    sLinkTurned = false;
    sFlyers.clear();
    ClearParticles();
    ClearChunks();
}

void Abort(PlayState* play) {
    if (play != nullptr && sLinkHeld && GET_PLAYER(play) != nullptr) {
        Player* player = GET_PLAYER(play);
        player->actor.scale = V(sLinkBaseScale, sLinkBaseScale, sLinkBaseScale);
        player->actor.shape.rot.x = 0;
        player->actor.shape.rot.z = 0;
    }
    sHoleScaleOverride = -1.0f;
    RestoreDayTime();
    sNightSaved = false;
    if (play != nullptr && sCamId != CAM_ID_NONE) {
        Play_ClearCamera(play, sCamId);
        Play_ChangeCameraStatus(play, CAM_ID_MAIN, CAM_STAT_ACTIVE);
        Player_SetCsActionWithHaltedActors(play, nullptr, PLAYER_CSACTION_7);
        play->envCtx.fillScreen = false;
    }
    if (play != nullptr) {
        RestoreHud();
    }
    ResetCinematicState();
    sOnEnd = nullptr;
    sState = DoomState::Idle;
}

void FinishCinematic(PlayState* play) {
    DoomEndFunc onEnd = sOnEnd;
    SPDLOG_INFO("[DOOM] cinematic finished; {}",
                onEnd != nullptr ? "running its ending (erase)" : "test version, waking Link");
    sOnEnd = nullptr;
    ResetCinematicState();
    RestoreDayTime();
    sNightSaved = false;
    // Keep the screen black while the game leaves the field.
    play->envCtx.fillScreen = true;
    play->envCtx.screenFillColor[0] = 0;
    play->envCtx.screenFillColor[1] = 0;
    play->envCtx.screenFillColor[2] = 0;
    play->envCtx.screenFillColor[3] = 255;
    if (onEnd != nullptr) {
        // The screen stays black; the ending (erasing the file) takes the game back to the title screen.
        sState = DoomState::Idle;
        RestoreHud();
        onEnd();
        return;
    }
    sState = DoomState::ToHouse;
    sArrived = false;
    Warp(play, ENTR_LINKS_HOUSE_CHILD_SPAWN, TRANS_TYPE_FADE_BLACK);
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
                SEQCMD_STOP_SEQUENCE(SEQ_PLAYER_BGM_MAIN, 20);
                sState = DoomState::ToField;
                sArrived = false;
                Warp(play, ENTR_HYRULE_FIELD_PAST_BRIDGE_SPAWN, TRANS_TYPE_FADE_WHITE);
            }
            break;
        case DoomState::ToField:
            if (sArrived) {
                ForceNight();
            }
            if (sArrived && play->sceneNum == SCENE_HYRULE_FIELD && play->transitionTrigger == TRANS_TRIGGER_OFF &&
                play->csCtx.state == CS_STATE_IDLE && GET_PLAYER(play) != nullptr) {
                sState = DoomState::Cinematic;
                BeginCinematic(play);
            }
            break;
        case DoomState::Cinematic:
            if (sFrame == kFar && !sTourDone) {
                // Link is gone: the hole swallows the Market, Kakariko and the castle before the aerial shot.
                sTourIndex = 0;
                WarpToNextStop(play);
                break;
            }
            if (play->sceneNum != SCENE_HYRULE_FIELD) {
                SPDLOG_WARN("[DOOM] left Hyrule Field mid-cinematic; aborted, nothing erased");
                sCamId = CAM_ID_NONE;
                Abort(play);
                break;
            }
            if (sFrame >= kEnd) {
                FinishCinematic(play);
                break;
            }
            UpdateCinematic(play);
            break;
        case DoomState::TourWarp:
            // Start while the white is still fading in, so Link is never seen standing there.
            if (sArrived) {
                ForceNight();
            }
            if (sArrived && GET_PLAYER(play) != nullptr) {
                if (play->csCtx.state == CS_STATE_IDLE) {
                    StartTourStop(play);
                } else if (++sTourWait > kTourArrivalWait) {
                    // A cutscene of that place won't end: skip it rather than fight its camera.
                    SPDLOG_WARN("[DOOM] tour: {} is playing a cutscene, skipped", kTourStops[sTourIndex].name);
                    sTourIndex++;
                    WarpToNextStop(play);
                }
            }
            break;
        case DoomState::Tour:
            UpdateTour(play);
            break;
        case DoomState::ReturnWarp:
            if (sArrived && play->sceneNum == SCENE_HYRULE_FIELD && GET_PLAYER(play) != nullptr) {
                if (play->csCtx.state == CS_STATE_IDLE || ++sTourWait > kTourArrivalWait) {
                    ResumeInField(play);
                }
            }
            break;
        case DoomState::ToHouse:
            if (sArrived && play->sceneNum == SCENE_LINKS_HOUSE && play->transitionTrigger == TRANS_TRIGGER_OFF) {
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
            sArrived = true;
            ForceNight();
            break;
        case DoomState::ToHouse:
            sArrived = true;
            break;
        case DoomState::TourWarp:
        case DoomState::ReturnWarp:
            sCamId = CAM_ID_NONE;
            sQuakeIdx = -1;
            sArrived = true;
            ForceNight(); // night from the first frame, under the white fade
            break;
        case DoomState::Cinematic:
        case DoomState::Tour:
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
    COND_HOOK(OnPlayerUpdate, true, DoomOnPlayerUpdate);
    COND_HOOK(OnPlayDrawEnd, true, DrawCinematic);
}

static RegisterShipInitFunc initFunc(RegisterDoom);

bool Queue(const char* summoner, DoomEndFunc onEnd) {
    DoomState expected = DoomState::Idle;
    if (!sState.compare_exchange_strong(expected, DoomState::Pending)) {
        SPDLOG_INFO("[DOOM] already running, request ignored");
        return false;
    }
    SPDLOG_INFO("[DOOM] queued by '{}' ({})", summoner != nullptr ? summoner : "",
                onEnd != nullptr ? "erases the save at the end" : "test version, nothing erased");
    std::lock_guard<std::mutex> lock(sStartMutex);
    sSummoner = summoner != nullptr ? summoner : "";
    sPendingEnd = onEnd;
    return true;
}

} // namespace

extern "C" void Doom_Start(const char* summoner) {
    Queue(summoner, nullptr);
}

extern "C" void Doom_StartWithEnding(const char* summoner, DoomEndFunc onEnd) {
    Queue(summoner, onEnd);
}

extern "C" int Doom_IsActive(void) {
    return sState != DoomState::Idle;
}
