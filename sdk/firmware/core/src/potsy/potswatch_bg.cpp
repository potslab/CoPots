// The background scenes, ported wholesale from PotsWatch-CYD's
// src/theme.cpp (same project, GPL-3.0). Every renderer below is the
// PotsWatch implementation as it ships there: the same stars, toaster flock,
// aquarium school, terminal columns, fireflies, fire heat field, snowfall
// world, Gibson corridor and synthwave sunset.
//
// Only the parts that belong to PotsWatch's own firmware are replaced:
//
//   - Settings::backgroundSelectable() is always true here (every one of the
//     eleven scenes is reachable from the CoPots settings row);
//   - the DetectionEngine the Gibson corridor reads its spectrum from is a
//     local, time-driven stand-in (there is no Bluetooth sensing in CoPots);
//   - Potsy::lastFootprint()/toasterNear()/mothmanUnlocked()/meatyUnlocked()
//     answer "nothing", so the scenes draw their ambient layers but none of
//     PotsWatch's tap-to-unlock easter eggs fire;
//   - DrawBand has no bands on this port's canvas (the hg renderer clips),
//     so its top()/bot() answer the whole screen.
//
// Banded framebuffers: the caller (potsy_glue::paint_background) calls this
// once per framebuffer window with the SAME now; draw_active_background()
// computes the frame's motion factor (s_animK) only on the first call with a
// new `now` and passes 0 to every later window, exactly as PotsWatch's
// drawActiveBackground() does on its two-band board. State steppers therefore
// advance once per logical frame and every window renders the same frame.
// PotsWatch sizes its background buffers from these (its build sets them to
// the board's longest side). CoPots has a 320 px long side on every panel the
// scenes are enabled for, which is PotsWatch's own default.
// The widest band a background is ever asked to fill; the fixed buffers
// below are sized from it (PotsWatch's default narrow board: 320 px).
#ifndef SQW_BG_MAX_W
#define SQW_BG_MAX_W 320
#endif
#ifndef SQW_BG_DENSITY
#define SQW_BG_DENSITY 1
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "Arduino.h"
#include "TFT_eSPI.h"
#include "caustic_tile.h"
#include "draw_band.h"
#include "lil_guy.h"
#include "potsy_glue.hpp"
#include "settings.h"
#include "state.h"
#include "theme.h"

static uint32_t s_sceneNow = 0;  // the frame's `now` (the Gibson stand-in reads it)

// PotsWatch's Gibson corridor reads a DetectionEngine: the spectrum bars are
// the sensor channels' activity, and a lock labels the newest detection.
// CoPots has no sensing, so this port supplies a deterministic, time-driven
// stand-in: the bars animate from the frame clock, and there is no log to
// lock onto. The type names come from state.h, unchanged.
struct Detection {
  uint8_t mac[6] = {0};
  uint32_t firstSeen = 0;
  bool restored = false;
  DetectionType type = DetectionType::UNKNOWN;
};

class DetectionEngine {
 public:
  size_t logCount() const { return 0; }
  const Detection* logAt(size_t) const { return nullptr; }
  // 0..255, one bar per channel: a few slow hashes of the frame clock so the
  // corridor's spectrum moves like a real one without any sensing.
  uint8_t channelActivity(uint8_t channel) const;
};

uint8_t DetectionEngine::channelActivity(uint8_t channel) const {
  const uint32_t t = s_sceneNow / 90u;  // frame clock, not wall time: one frame renders alike in every pass
  uint32_t h = (static_cast<uint32_t>(channel) + 1u) * 0x9e3779b9u;
  h ^= t * 0x85ebca6bu;
  h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12;
  const uint32_t slow = (h >> 8) & 0xFFu;
  const uint32_t pulse = ((t * (7u + (channel % 5u) * 3u) + channel * 29u) % 61u);
  int v = static_cast<int>(slow) + (pulse > 54u ? 60 : 0) - 48;
  if (v < 0) v = 0;
  if (v > 255) v = 255;
  return static_cast<uint8_t>(v);
}

// PotsWatch's character reports where he stands so the rain can part around
// him and the toasters can warn him. CoPots's Potsy draws on top and does not
// play those reactions: the scene stays complete, the interaction does not.
namespace Potsy {
inline bool lastFootprint(int&, int&, int&, int&) { return false; }
inline void toasterNear(int, int) {}
inline bool mothmanUnlocked() { return false; }
inline bool meatyUnlocked() { return false; }
}  // namespace Potsy

namespace Theme {


// ---- PotsWatch bits the scenes reference but CoPots does not own ----------
// The scene renderers below are copied verbatim, so they still name the state
// PotsWatch's own screens kept for tap-to-unlock easter eggs (the moon's
// werewolf, the owl's quips, the igloo and the lodge knocks). CoPots has no
// taps on the backdrop; the drawing code runs, the publish/consume hooks have
// nothing to feed, and the ambient layers (moon, owl on its perch, igloo,
// lodge) still draw.

// PotsWatch's title-bar icon metrics, used by the Gibson label placement.
static const int SETTINGS_ICON_W = 28;
static const int ICON_BOX_H      = 20;
static const int ROTATE_HIT_W    = 55;
static const int ROTATE_ICON_W   = 28;

// The ski hill's yeti poses (pet.h in PotsWatch; here the hill alone uses
// them). The five-pose sprite is kept whole: drawSnowfall's chase calls it.
enum class YetiPose : uint8_t { WALK, STAND, NAP, FLINCH };
struct YetiRig {
  int8_t arms[2][4];
  int8_t hop, crouch, lean, hip, behind, mouth, lLift, rLift, headShift, bulge;
  bool   eyesOff;
};
void drawYeti(TFT_eSPI& t, int x, int baseY, uint32_t now, YetiPose pose);
void drawYetiRig(TFT_eSPI& t, int x, int baseY, uint32_t now, const YetiRig& r);
static const int YETI_W = 36, YETI_H = 42;

// The owl on the fire's perch and the igloo/lodge the snow trail passes.
static int      s_owlX = 0, s_owlY = 0, s_owlBubX = 0, s_owlBubY = 0, s_owlBubW = 0, s_owlBubH = 0;
static uint32_t s_owlReekAt = 0;
static bool     s_owlReekPending = false;
static bool     s_owlAsks = true;
static void setOwlAsks(bool on) { s_owlAsks = on; }
static const uint8_t LODGE_KNOCKS_NEEDED = 5;
static int      s_lodgeHitX = -1, s_lodgeHitY = 0;
static uint32_t s_lodgeAt = 0;
static uint8_t  s_lodgeKnocks = 0;
static uint32_t s_lodgeKnockAt = 0;
static bool     s_lodgePending = false;
static const uint8_t  IGLOO_KNOCKS_NEEDED = 3;
static const uint32_t IGLOO_KNOCK_WINDOW  = 6000;
static int      s_iglooHitX = -1, s_iglooHitY = 0;
static uint32_t s_iglooAt = 0, s_iglooKnockAt = 0;
static uint8_t  s_iglooKnocks = 0;
static bool     s_iglooPending = false;

// The hit boxes the scenes publish for PotsWatch's taps: nothing here reads
// them, so they are no-ops (the characters and the moon still draw).
static void publishGoldToaster(int, int, int, int, uint32_t) {}
static void publishFlockToaster(uint8_t, int, int, int, int, uint32_t) {}
static void publishLilGuy(int, int, int, int, uint32_t) {}
static void publishLodge(int, int, uint32_t) {}
static void publishBigEye(int, int, int, int8_t, uint32_t) {}
static void bigEyeGone(int8_t) {}
static void bigEyesForget() {}
static void drawEyeCatchFx(TFT_eSPI&, uint32_t) {}
static uint8_t lodgeKnocks() { return s_lodgeKnocks; }

// The pet-face rungs PotsWatch's speech bubbles step down through. The hg
// font has one face, so this is the font-1 rung at size 1 throughout; the
// bubbles still size themselves off textWidth()/fontHeight().
static void petFontOn(TFT_eSPI& t) { t.setTextFont(1); t.setTextSize(1); }
static bool petFontSmaller(TFT_eSPI&) { return false; }

void drawBackgroundOverlay(TFT_eSPI& t, uint32_t now);

// PotsWatch's per-frame motion factor: a stepper multiplies its per-call
// increment by s_animK, so it moves the same distance per second at any frame
// rate. draw_active_background() sets it from the elapsed time on the first
// band of a frame and to 0 on every later band.
static const uint32_t ANIM_REF_MS = 50;
static float          s_animK     = 1.0f;
// The fire heat grid's dice (PotsWatch keeps it next to the tap code).
static uint32_t       s_fireRng   = 0;
static int            s_bgFloor   = -1;
static int            s_bgTextTop = -1;

// ---- scene slice: DIGITAL RAIN --------------------------------------------

// ---- scene slice: DIGITAL RAIN ------------------------------------------------
static const int MAX_COLS = (SQW_BG_MAX_W / 5 > 96) ? SQW_BG_MAX_W / 5 : 96;
static const int MAXTRAIL = 24;
// On the 320-wide boards these three buffers are in .bss, not on the heap.
// The reason is measured, not theoretical: by the first loop an RL Phantom
// has 12 KB free and a largest block of 1140 bytes, because WiFi, Bluetooth
// and the SD mount have been through the heap since boot. A 2.3 KB malloc
// there fails, the draw falls back to a flat fill, and the background is
// simply absent -- reported exactly that way (DIGITAL, TERMINAL and FIRE
// missing; every other background is heap-free and drew fine). Statics do
// not fragment, and 10 KB of .bss is cheaper than a background that is not
// there. The wide boards keep the heap version: they have PSRAM, they are
// not the ones with the problem, and there is no reason to make them pay.
#define BG_STATIC_BUFFERS (SQW_BG_MAX_W <= 320)
#if BG_STATIC_BUFFERS
// ONE arena for all three of them, not three arrays: only one background
// draws at a time, so the rain's 2.3 KB, the terminal's 1.7 KB and the
// fire's 6.4 KB never need to exist together. Kept as separate stores they
// cost 10.4 KB of .bss, and on an RL Phantom that was the difference
// between booting and not -- 27 KB free with a 15 KB largest block before
// NimBLEDevice::init(), which then waited forever and left a black screen.
// Sized to the largest of the three (fire, on every 320-wide board); the
// static_asserts after the three accessors hold the other two to it.
static constexpr size_t BG_ARENA_BYTES = (size_t)(SQW_BG_MAX_W / 4) * 80;
// Two arenas, not one: bgArena holds the current scene's State (claimed by
// bgState below), while the rain's glyph grid, the terminal's columns and
// the fire's heat grid reuse a second block of the same size. They must not
// alias the State (the rain's State is claimed on every draw).
alignas(8) static uint8_t bgArena[BG_ARENA_BYTES];
alignas(8) static uint8_t bgBufArena[BG_ARENA_BYTES];
#else
// Wide boards (3.5", 7", Tab5): the arena is heap-backed, allocated once on
// the first background draw. Same size, same static_asserts -- the boards
// here have PSRAM and the heap headroom the narrow ones lack.
static constexpr size_t BG_ARENA_BYTES = (size_t)(SQW_BG_MAX_W / 4) * 80;
static uint8_t* bgArena = nullptr;
#endif
static uint8_t (*s_rainBuf)[MAXTRAIL] = nullptr;
static bool      s_rainInited = false;
#if BG_STATIC_BUFFERS
static uint8_t (*bgRainStore())[MAXTRAIL] {
    return reinterpret_cast<uint8_t (*)[MAXTRAIL]>(bgBufArena);
}
static_assert((size_t)MAX_COLS * MAXTRAIL <= BG_ARENA_BYTES,
              "the rain's buffer must fit the shared background arena");
#endif
static void releaseRain() {
    s_rainInited = false;
#if !BG_STATIC_BUFFERS
    if (s_rainBuf) { free(s_rainBuf); s_rainBuf = nullptr; }
#endif
}

// ---- one block of RAM for whichever background is showing -----------------
// Every animated background keeps its flock, school, columns or sparks between
// frames. As plain statics that was all of them at once, 7.7 KB of fixed RAM
// on a 320-wide board, although only one background is ever drawn: the list
// screens that draw one behind them all draw the same Settings::background().
// Sharing one block makes it 1.5 KB (FIREFLIES is the largest), 6 KB back.
// SYNTHWAVE is not in here: it is small, and the boot splash draws it before
// the main background, so it would only cost the other one a fresh start.
//
// So each background's state is a struct (bgst_*::State, next to its draw
// function), and they take turns in one arena the size of the largest. A
// background claims it at the top of its draw call; if another one held it,
// the struct is built fresh, which is the same start every static had at boot.
// Coming back to a background starts it over rather than resuming it.
//
// bgState() and the arena are defined at the end of the file, after every
// State, so the arena can be sized as the largest of them and each claim can
// check at compile time that its State fits.
enum BgStateId : uint8_t {
    BGS_NONE = 0, BGS_RAIN, BGS_STARS, BGS_TOASTERS, BGS_AQUARIUM,
    BGS_FIREFLIES, BGS_FIRE, BGS_SNOW, BGS_GIBSON
};
template <typename T> static T& bgState(uint8_t id);

namespace bgst_rain {
static const uint8_t NPOP = 5;
struct State {
    int16_t  yPos[MAX_COLS] = {};
    uint8_t  ySpeed[MAX_COLS] = {};
    float    yTick[MAX_COLS] = {};
    uint8_t  colHue[MAX_COLS] = {};
    uint8_t  colLen[MAX_COLS] = {};
    uint8_t  colDepth[MAX_COLS] = {};
    bool     colSurge[MAX_COLS] = {};
    uint16_t popX[NPOP] = {}, popY[NPOP] = {};
    uint8_t  popAge[NPOP] = {}, popHue[NPOP] = {}, popCh[NPOP] = {};
    uint32_t boltAt = 0, boltNext = 0;
    uint32_t sweepAt = 0;
    uint32_t tearAt = 0, tearNext = 0;
    uint16_t splashX[6] = {};
    uint8_t  splashAge[6] = {}, splashHue[6] = {};
    bool     fxInit = false;
    int      lastCols = -1;
    int      redCol = -1;
    uint32_t redFrom = 0, redNext = 0;
};
}  // namespace bgst_rain

// TH3 0N3's door. Every half a minute to a minute, one glyph in one slow
// column falls red -- drawn big, so it is a target and not a speck -- and a
// tap on it earns the coat. Where it was the last frame it was drawn, and
// when; backgroundTap() believes only the last quarter second, the same
// freshness rule as the owl and the eye.
//
// The main screen says every frame whether to send it (off once the coat
// is earned). The rain falls behind LOG, SETTINGS and the rest too, where
// a tap goes to the screen and not the rain -- so it only falls red while
// that word is fresh, which is to say on the main screen.
static bool     s_redGlyphOn = false;
static uint32_t s_redGlyphSaid = 0;
static int      s_redX = 0, s_redY = 0;
static uint32_t s_redAt = 0;
static bool     s_redPending = false;
void setRedGlyph(bool on) { s_redGlyphOn = on; s_redGlyphSaid = millis(); }

void drawDigitalRain(TFT_eSPI& t, uint32_t now, int yStart, int yEnd, bool advance) {
    // Dense columns with long, smoothly-decaying trails. Glyphs are plain
    // ASCII (the default GLCD font can't render UTF-8 katakana correctly)
    // from a dense symbol/letter/digit set. Column count adapts to width so
    // this works from 240px portrait through cyd35's 480px landscape.
    //
    // The rule here is ADD, never subtract. An earlier pass at this shortened
    // the trails and dimmed most columns, which bought 2.6ms of frame time
    // nobody had asked for and cost the thing the effect is actually for --
    // there was simply less rain. Trails are longer than the original now,
    // not shorter, and the cheap wins below (white-hot heads, per-drop
    // colour, shimmer, glow) all cost either nothing or O(cols).
    static const int  SPACING  = 5;
    static const char GLYPHS[] =
        "01" "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "!@#$%^&*<>{}[]/\\|+=~" "POTSPUSI";
    static const int  GLN      = sizeof(GLYPHS) - 1;
    static const int  MINTRAIL = 17;      // averages ~21, just under the old flat 22
    // Ordered cool -> warm so that indexing them by depth gives distance:
    // violet sits at the back, pink at the front.
    static const uint16_t HUES[4] = { VAPOR_PURPLE, CYAN, GREEN, VAPOR_PINK };
    // One switch back to the old behaviour, where hue was rolled at random
    // per drop and had nothing to do with how far away it was.
    static const bool RAIN_DEPTH_HUE = true;
    bgst_rain::State& bgS = bgState<bgst_rain::State>(BGS_RAIN);

    int cols = t.width() / SPACING;
    if (cols > MAX_COLS) cols = MAX_COLS;
    if (cols < 1) cols = 1;

    auto& yPos   = bgS.yPos;
    auto& ySpeed = bgS.ySpeed;
    auto& yTick  = bgS.yTick;            // frames' worth, in s_animK units
    // Per-DROP, re-rolled every time a column recycles. Hue used to be
    // HUES[i % 3], which made column 0 permanently pink, column 1
    // permanently cyan and so on -- a fixed stripe pattern across the whole
    // screen that never changed for the life of the boot, and the most
    // obviously machine-made thing about the effect.
    auto& colHue = bgS.colHue;
    auto& colLen = bgS.colLen;
    // Depth, 0 far .. 255 near, driving brightness and fall speed together.
    // Deliberately a NARROW range: pushing the far end down to 27% made half
    // the screen look washed out rather than distant.
    auto& colDepth = bgS.colDepth;
    // A rare drop that is longer, faster and burns white most of the way
    // down. Costs nothing extra -- it is a column that already exists.
    auto& colSurge = bgS.colSurge;
    if (!s_rainBuf) {
#if BG_STATIC_BUFFERS
        s_rainBuf = bgRainStore();
        memset(s_rainBuf, 0, (size_t)MAX_COLS * MAXTRAIL);
#else
        s_rainBuf = (uint8_t(*)[MAXTRAIL])malloc(MAX_COLS * MAXTRAIL);
        // No room for it: a flat band, the same answer fire gives. The
        // screen stays legible and the next frame tries again.
        if (!s_rainBuf) { t.fillRect(0, yStart, t.width(), yEnd - yStart, BG); return; }
#endif
        s_rainInited = false;
    }
    uint8_t (*const charBuf)[MAXTRAIL] = s_rainBuf;
    // Wind, lightning and splashes. All three are O(cols) or O(1), and none
    // of them draws an extra glyph cell -- cells are the only thing on this
    // screen that costs real pixels, so motion is where the budget goes.
    // Glyphs that break loose, grow and fade. Drawn with a transparent
    // background so they read as rising OFF the rain rather than punching
    // holes in it -- at most five, so a handful of extra glyphs a frame.
    using bgst_rain::NPOP;
    auto& popX = bgS.popX;     auto& popY = bgS.popY;
    auto& popAge = bgS.popAge; auto& popHue = bgS.popHue; auto& popCh = bgS.popCh;
    auto& boltAt = bgS.boltAt; auto& boltNext = bgS.boltNext;
    // CRT roll bar and the VHS head-switch tear. Both are decided once per
    // frame and applied as a per-cell comparison, so neither draws a single
    // extra glyph.
    auto& sweepAt = bgS.sweepAt;
    auto& tearAt = bgS.tearAt; auto& tearNext = bgS.tearNext;
    auto& splashX = bgS.splashX;
    auto& splashAge = bgS.splashAge; auto& splashHue = bgS.splashHue;
    auto& fxInit = bgS.fxInit;
    auto& lastCols = bgS.lastCols;

    auto respawn = [&](int i, bool anywhere) {
        colSurge[i] = (random(0, 14) == 0);
        colDepth[i] = colSurge[i] ? 255 : (uint8_t)random(0, 256);
        // Far drops fall slower; a surge drops fastest of all. ySpeed is a
        // tick divider, so smaller is faster.
        ySpeed[i]   = colSurge[i] ? 2
                                  : (uint8_t)(5 - ((uint16_t)colDepth[i] * 3u) / 255u);
        if (ySpeed[i] < 1) ySpeed[i] = 1;
        // Hue follows depth rather than being rolled at random: far drops
        // run cool, near ones warm, so the field reads as having space in
        // it instead of four colours scattered arbitrarily. Set
        // RAIN_DEPTH_HUE to false for the old random roll.
        colHue[i]   = RAIN_DEPTH_HUE ? (uint8_t)(colDepth[i] >> 6)
                                     : (uint8_t)random(0, 4);
        colLen[i]   = colSurge[i] ? MAXTRAIL : (uint8_t)random(MINTRAIL, MAXTRAIL + 1);
        yTick[i]    = (uint8_t)random(0, ySpeed[i] ? ySpeed[i] : 1);
        yPos[i]     = anywhere ? (int16_t)random(yStart, yEnd)
                               : (int16_t)(yStart - random(0, 90));
    };

    if (!s_rainInited || cols != lastCols) {
        for (int i = 0; i < cols; i++) {
            respawn(i, true);
            for (int j = 0; j < MAXTRAIL; j++) charBuf[i][j] = (uint8_t)random(0, GLN);
        }
        s_rainInited = true;
        lastCols = cols;
    }

    if (!fxInit) {
        for (uint8_t k = 0; k < 6; k++) splashAge[k] = 0;
        for (uint8_t k = 0; k < NPOP; k++) popAge[k] = 0;
        boltNext = now + (uint32_t)random(14000, 32000);
        fxInit = true;
    }

    // LIGHTNING. Every 14-32s the field flares white for ~140ms and decays.
    // Costs one comparison: it scales an alpha that is already computed.
    if (advance && now >= boltNext) {
        boltAt   = now;
        boltNext = now + (uint32_t)random(14000, 32000);
    }
    const uint32_t boltAge = now - boltAt;
    const uint16_t boltAmt = (boltAt && boltAge < 140)
                             ? (uint16_t)(160u - (boltAge * 160u) / 140u) : 0;

    // CRT SWEEP. One pass down the field every ten seconds, then nothing --
    // it used to roll continuously, which at three seconds a pass made it
    // scenery rather than an event.
    //
    // What makes the bar legible is the blanking gap: the beam is off
    // during retrace, so a few rows go DARK immediately ahead of the bright
    // edge. Dark-then-hard-bright-then-short-decay is the whole effect. An
    // earlier attempt was a pure brightness lift with a long falloff, which
    // on a black field reads as a vague haze -- there is nothing for a
    // bright edge to be bright AGAINST.
    //
    // Driven off elapsed time rather than an accumulator, so the pass takes
    // the same wall-clock time regardless of frame rate, and parking it far
    // off screen between passes means every per-cell test below is simply
    // false for the other nine seconds.
    static const uint32_t SWEEP_PERIOD_MS = 10000;
    static const uint32_t SWEEP_TRAVEL_MS = 1200;
    if (advance && (now - sweepAt) >= SWEEP_PERIOD_MS) sweepAt = now;
    const uint32_t sweepAge = now - sweepAt;
    const int      travel   = (yEnd - yStart) + 80;
    const int rollAt = (sweepAt && sweepAge < SWEEP_TRAVEL_MS)
                       ? (yStart - 40 + (int)(((uint32_t)travel * sweepAge)
                                              / SWEEP_TRAVEL_MS))
                       : -30000;

    // VHS HEAD-SWITCH TEAR. On tape the bottom few lines are written by a
    // different head and never quite line up, so they sit torn sideways.
    // Here it fires as an occasional glitch rather than permanently.
    if (advance && now >= tearNext) {
        tearAt   = now;
        tearNext = now + 5000u + (uint32_t)random(0, 9000);
    }
    const bool tearOn = (tearAt != 0) && (now - tearAt < 260u);
    const int  tearY  = yEnd - 14;
    const int  tearDx = tearOn ? (int)random(-7, 8) : 0;

    // POTSY DISPLACES THE RAIN. Columns behind him are knocked back and
    // pushed aside, so he stands IN the field rather than on top of it.
    // Per column, not per cell -- his footprint is one comparison against
    // each column's x.
    int sqCx = 0, sqHalf = 0, sqTop = 0, sqBot = 0;
    const bool sqHere = Potsy::lastFootprint(sqCx, sqHalf, sqTop, sqBot);

    // The red glyph: which column carries it, when it started, when the next.
    // Picked from the columns whose heads have just come in at the top, the
    // slowest of them, and never one falling behind him.
    auto& redCol = bgS.redCol;
    auto& redFrom = bgS.redFrom; auto& redNext = bgS.redNext;
    const bool redHere = s_redGlyphOn && s_redGlyphSaid && (uint32_t)(millis() - s_redGlyphSaid) < 500u;
    if (!redHere) redCol = -1;
    if (advance && redHere) {
        if (redCol >= 0 && (redCol >= cols ||
                            yPos[redCol] - 16 >= yEnd || now - redFrom > 12000u)) redCol = -1;
        if (redCol < 0) {
            if (!redNext) redNext = now + 20000u + (uint32_t)random(0, 20000);
            else if (now >= redNext) {
                int best = -1;
                for (int i = 0; i < cols; i++) {
                    if (yPos[i] < yStart + 16 || yPos[i] > yStart + 70) continue;
                    const int d = 3 + i * SPACING - sqCx;
                    if (sqHere && (d < 0 ? -d : d) < sqHalf + 18) continue;
                    if (best < 0 || ySpeed[i] > ySpeed[best]) best = i;
                }
                if (best >= 0) {
                    redCol = best; redFrom = now;
                    redNext = now + 30000u + (uint32_t)random(0, 30000);
                }
            }
        }
    }
    int redX = -1, redY = 0;

    // Full-band clear every frame, same as every other background style.
    // Without it a column that just wrapped skips its narrow vertical strip
    // for several frames, and nothing else ever repaints that strip -- so
    // anything drawn over it last frame (Potsy included, since he no
    // longer erases his own footprint) is left behind as a stale smear.
    t.fillRect(0, yStart, t.width(), yEnd - yStart, BG);

    t.setTextSize(1);
    // Column advance is gated: yTick is a call-counted divider, not
    // now-based, so calling this twice per logical frame would otherwise
    // fall the rain at double speed.
    if (advance) {
        for (int i = 0; i < cols; i++) {
            // Two cells somewhere in the trail flicker to different glyphs.
            // Freezing characters entirely was the right fix for the old
            // reshuffle-every-frame noise but went a step too far and left
            // the trails completely static. Rolling a couple of cells per
            // column keeps the shimmer at O(cols) rather than O(cells).
            charBuf[i][random(1, colLen[i])] = (uint8_t)random(0, GLN);
            if (random(0, 2)) charBuf[i][random(1, colLen[i])] = (uint8_t)random(0, GLN);

            yTick[i] += s_animK;
            if (yTick[i] >= (float)ySpeed[i]) {
                yTick[i] = 0.0f;
                yPos[i] += 8;
                // A fresh glyph enters at the head; everything already in
                // the buffer shifts one slot further from it.
                for (int j = MAXTRAIL - 1; j > 0; j--) charBuf[i][j] = charBuf[i][j - 1];
                charBuf[i][0] = (uint8_t)random(0, GLN);
                // SPLASH. A head reaching the floor throws a brief flare
                // sideways -- the one place the rain previously just
                // stopped existing. Six slots, oldest reused.
                if (yPos[i] >= yEnd - 8 && yPos[i] < yEnd) {
                    uint8_t slot = 0, oldest = 0;
                    for (uint8_t k = 0; k < 6; k++) {
                        if (splashAge[k] == 0) { slot = k; break; }
                        if (splashAge[k] > oldest) { oldest = splashAge[k]; slot = k; }
                    }
                    splashX[slot]   = (uint16_t)(3 + i * SPACING);
                    splashHue[slot] = colHue[i];
                    splashAge[slot] = 1;
                }
                // Occasionally a glyph breaks off the head and floats.
                if (random(0, 90) == 0 && yPos[i] > yStart + 20 && yPos[i] < yEnd - 20) {
                    for (uint8_t k = 0; k < NPOP; k++) {
                        if (popAge[k]) continue;
                        popX[k]   = (uint16_t)(3 + i * SPACING);
                        popY[k]   = (uint16_t)yPos[i];
                        popCh[k]  = charBuf[i][0];
                        popHue[k] = colHue[i];
                        popAge[k] = 1;
                        break;
                    }
                }
                if (yPos[i] > yEnd + colLen[i] * 8) respawn(i, false);
            }
        }
    }

    for (int i = 0; i < cols; i++) {
        const uint16_t hue   = HUES[colHue[i]];
        const int      len   = colLen[i];
        const bool     surge = colSurge[i];
        // Depth as a brightness ceiling, 170..255. Narrow on purpose.
        const uint16_t deep = (uint16_t)(170u + ((uint16_t)colDepth[i] * 85u) / 255u);
        const int xBase = 3 + i * SPACING;
        // Near drops lean further than far ones, so a gust reads with depth
        // instead of shunting the whole screen at once.
        // How far into his silhouette this column falls, 0 outside.
        int sqPush = 0, sqDim = 0;
        if (sqHere) {
            const int d = xBase - sqCx;
            const int a = d < 0 ? -d : d;
            if (a < sqHalf + 10) {
                // Nearest the middle of him gets pushed hardest and dimmed
                // most; it tapers off to nothing at the edge of the push
                // zone so there is no hard line down the screen.
                const int strength = ((sqHalf + 10) - a) * 255 / (sqHalf + 10);
                sqPush = ((d < 0 ? -1 : 1) * strength * 7) / 255;
                sqDim  = strength;
            }
        }
        for (int j = 0; j < len; j++) {
            const int16_t ry = (int16_t)(yPos[i] - j * 8);
            if (ry < yStart || ry >= yEnd) continue;
            // Near drops lean further than far ones, so a gust reads with
            // depth instead of shunting the whole screen at once.
            int x = xBase + sqPush;
            // Inside the roll bar the row is dragged sideways; on the tear
            // it is dragged further still.
            const int rd = ry - rollAt;
            // Rows inside the bright core get dragged sideways, the way a
            // tracking error smears the lines it passes through.
            if (rd >= 0 && rd < 4)       x += 5 - rd;
            if (tearOn && ry >= tearY)   x += tearDx;

            // Fade in across the top few rows. Drops used to appear at full
            // brightness the instant they crossed yStart, which popped.
            uint16_t edge = 255;
            if (ry < yStart + 16) edge = (uint16_t)(((ry - yStart) * 255) / 16);
            // Only dim behind him where he actually is vertically, so the
            // rain above and below his head is untouched.
            if (sqDim && ry >= sqTop && ry <= sqBot)
                edge = (uint16_t)((edge * (uint16_t)(255 - (sqDim * 3) / 4)) / 255u);

            const char buf[2] = { GLYPHS[charBuf[i][j]], 0 };
            uint16_t fg, bg;
            // A white-hot core that decays INTO the hue, rather than the head
            // simply being the hue. The leading character is the brightest
            // thing on screen and the colour trails behind it. On a surge the
            // white runs three cells deep instead of one.
            const int hot = surge ? 3 : 1;
            if (j < hot) {
                uint16_t a = (uint16_t)(((uint32_t)deep * edge) / 255u);
                // Heads blank across the retrace gap too -- a bar that only
                // suppressed the trails would leave the heads hanging in
                // the dark, which reads as a bug rather than a sweep.
                if (rd >= -5 && rd < 0) a = (uint16_t)(a / 7u);
                fg = blend(BG, WHITE, a);
                (void)boltAmt;
                // The glow is free: the glyph's own opaque background fill is
                // drawn either way, so it is tinted rather than left at BG.
                bg = blend(BG, hue, (uint16_t)(a / (surge ? 3u : 4u)));
            } else {
                // (len - j) / (len - hot), squared, in integers: a float
                // divide per glyph is ~1,300 a frame, and the C5s have no FPU.
                const uint32_t fn = (uint32_t)(len - j), fd = (uint32_t)(len - hot);
                uint32_t a = ((surge ? 245u : 225u) * fn * fn) / (fd * fd);
                a = (a * deep) / 255u;
                a = (a * edge) / 255u;
                // Lightning lifts the trail toward white without touching
                // the heads, which are already white -- so the flash reads
                // as the whole field catching the light, not as a fade.
                // Retrace gap: five rows immediately ahead of the bar are
                // knocked down to near nothing. This is what the bright
                // edge is read against.
                if (rd >= -5 && rd < 0) a = (a * 22u) / 255u;
                uint16_t lift = boltAmt;
                if (rd >= 0 && rd < 18) {
                    // Hard core for three rows, then a short decay -- short
                    // on purpose, since a long tail is exactly the haze the
                    // first version turned into.
                    const uint16_t rl = (rd < 3) ? 225u
                                                 : (uint16_t)(150u - (rd - 3) * 10u);
                    if (rl > lift) lift = rl;
                }
                fg = lift ? blend(blend(BG, hue, (uint16_t)a), WHITE, lift)
                          : blend(BG, hue, (uint16_t)a);
                bg = (j <= hot + 1) ? blend(BG, hue, (uint16_t)(a / 6u)) : BG;
            }
            t.setTextColor(fg, bg);
            t.setCursor(x, ry);
            t.print(buf);
            if (i == redCol && j == 2) { redX = x; redY = ry; }
        }
    }
    // Over the column, twice the size, in red with a dark red glow. The
    // glyph itself is whatever that cell is showing.
    if (redX >= 0) {
        const char rb[2] = { GLYPHS[charBuf[redCol][2]], 0 };
        const int gx = redX - 3, gy = redY - 4;
        t.setTextSize(2);
        t.setTextColor((uint16_t)0xF945, (uint16_t)0x5800);
        t.setCursor(gx, gy);
        t.print(rb);
        t.setTextSize(1);
        s_redX = gx + 6; s_redY = gy + 8; s_redAt = now ? now : 1;
    }

    // Grow-and-fade glyphs. Size steps 1 -> 2 -> 3 over the life while the
    // colour washes out, and each one drifts upward, so a character looks
    // like it is lifting off the screen toward the viewer. Transparent
    // background (single-argument setTextColor) is what makes it overlay
    // the rain instead of stamping a black box over it.
    if (advance) for (uint8_t k = 0; k < NPOP; k++) if (popAge[k]) {
        if (++popAge[k] > 15) popAge[k] = 0;
    }
    for (uint8_t k = 0; k < NPOP; k++) {
        if (!popAge[k]) continue;
        const uint8_t age = popAge[k];
        const uint8_t sz  = (age < 5) ? 1 : (age < 10 ? 2 : 3);
        const uint16_t a  = (uint16_t)(235u - (uint16_t)age * 15u);
        const char pb[2] = { GLYPHS[popCh[k]], 0 };
        t.setTextSize(sz);
        t.setTextColor(blend(BG, HUES[popHue[k]], a));
        // Re-centre as it grows so it swells about its own middle rather
        // than expanding down and to the right off its anchor.
        t.setCursor((int)popX[k] - (sz - 1) * 3, (int)popY[k] - age - (sz - 1) * 4);
        t.print(pb);
    }
    t.setTextSize(1);

    // Splashes last ~8 ticks, spreading and fading. Two short horizontal
    // strokes each, so the whole effect is at most twelve drawFastHLine
    // calls in a frame where any are alive at all.
    if (advance) for (uint8_t k = 0; k < 6; k++) if (splashAge[k]) {
        if (++splashAge[k] > 8) splashAge[k] = 0;
    }
    for (uint8_t k = 0; k < 6; k++) {
        if (!splashAge[k]) continue;
        const uint8_t  age  = splashAge[k];
        const int      sp   = age * 2;
        const uint16_t a    = (uint16_t)(200u - (uint16_t)age * 24u);
        const uint16_t col  = blend(BG, HUES[splashHue[k]], a);
        const int      sy   = yEnd - 2;
        t.drawFastHLine((int)splashX[k] - sp, sy, sp, col);
        t.drawFastHLine((int)splashX[k] + 1,  sy, sp, col);
    }
}

// Defined below, next to the aquarium that first needed it. Declared
// here because drawStarfield sits earlier in the file and its nebula
// gradient is exactly the kind of smooth dark ramp RGB332 bands worst.

// ---- scene slice: STARFIELD ---------------------------------------------------
static uint16_t ditherRGB(TFT_eSPI& t, float r, float g, float b, uint8_t cell);

// The catchable eye in the Starfield junk field. Defined next to
// backgroundTap(), which is what consumes them, and declared here for the
// same reason ditherRGB is: drawStarfield sits earlier in the file.
//
// An eye only becomes a target once it has grown past this radius. Below it
// the thing is a speck at the vanishing point that nobody could deliberately
// hit, so it is neither tappable nor counted as one that got away. Half of
// drawStarfield's 52px size cap.
static const int EYE_CATCH_MIN_R = 26;

// Knock on the lodge door: five taps on the SNOWFALL lodge, same count and
// same window as the moon. Declared here because drawSnowfall sits earlier in
// the file than backgroundTap(), which is what consumes them.
static void publishLilGuy(int x, int baseY, int w, int h, uint32_t now);
static void publishLodge(int cx, int ridgeY, uint32_t now);
uint8_t lodgeKnocks();
static void publishBigEye(int cx, int cy, int r, int8_t slot, uint32_t now);
static void bigEyeGone(int8_t slot);
static void drawEyeCatchFx(TFT_eSPI& t, uint32_t now);

// Hue helper for the nebula and the warp tint. Only used by the
// starfield, which is the one background that wants arbitrary hues
// rather than the fixed theme palette.
static void hsv2rgb(float h, float s, float v, float& r, float& g, float& b) {
    h -= floorf(h);
    const float i = floorf(h * 6.0f);
    const float f = h * 6.0f - i;
    const float p = v * (1.0f - s);
    const float q = v * (1.0f - f * s);
    const float u = v * (1.0f - (1.0f - f) * s);
    switch ((int)i % 6) {
        case 0:  r = v; g = u; b = p; break;
        case 1:  r = q; g = v; b = p; break;
        case 2:  r = p; g = v; b = u; break;
        case 3:  r = p; g = q; b = v; break;
        case 4:  r = u; g = p; b = v; break;
        default: r = v; g = p; b = q; break;
    }
}

// The junk that comes through the portals. Everything is drawn from
// primitives at an arbitrary size, so the same routine covers a speck on
// the horizon and something filling a third of the screen -- which is
// the whole trick behind objects that fly AT you rather than across.
//
// Every object opens with a black underlay: the one or two shapes that
// define its outer contour, drawn a pixel or two oversized in black,
// before the real art goes on top. That single pass is the biggest
// readability win here -- without it these dissolve into a moving
// starfield, because nothing separates object from background. It is
// the same reason the boot subtitle carries a drop shadow.
//
// Below about 4px none of the detail survives, so they degrade to a
// coloured blob rather than a smear of overlapping circles.
static const uint8_t JUNK_KINDS = 8;
static void drawJunk(TFT_eSPI& t, uint8_t kind, int x, int y, int s, uint32_t now) {
    using namespace Theme;
    if (s < 4) {
        static const uint16_t FAR_TINT[JUNK_KINDS] = { 0 };
        (void)FAR_TINT;
        t.fillCircle(x, y, s < 1 ? 1 : s, VAPOR_PINK);
        return;
    }
    // Proportional helper: every offset below is a fraction of s, so the
    // art scales without a second set of numbers.
    auto P = [s](float f) { return (int)(s * f); };

    switch (kind) {
        case 0: {   // eyeball
            const uint16_t sclera = WHITE;
            const uint16_t shade  = (uint16_t)0xEF1D;
            t.fillCircle(x, y, s + 1, BLACK);
            t.fillCircle(x, y, s, sclera);
            t.fillCircle(x - P(0.06f), y + P(0.10f), P(0.94f), shade);
            t.fillCircle(x, y - P(0.06f), P(0.90f), sclera);
            t.fillCircle(x + P(0.16f), y, P(0.58f), (uint16_t)0x098F);
            t.fillCircle(x + P(0.16f), y, P(0.50f), (uint16_t)0x1B9C);
            for (uint8_t k = 0; k < 12; k++) {          // iris spokes
                const float a = (float)k * 0.5236f;
                t.drawLine(x + P(0.16f) + (int)(cosf(a) * P(0.20f)),
                           y            + (int)(sinf(a) * P(0.20f)),
                           x + P(0.16f) + (int)(cosf(a) * P(0.48f)),
                           y            + (int)(sinf(a) * P(0.48f)),
                           (uint16_t)0x0A55);
            }
            t.fillCircle(x + P(0.16f), y, P(0.24f), BLACK);
            t.fillCircle(x - P(0.08f), y - P(0.36f), P(0.17f), sclera);
            t.fillCircle(x + P(0.40f), y + P(0.30f), P(0.07f) + 1, sclera);
            const uint16_t vein = (uint16_t)0xD104;
            t.drawLine(x - P(0.96f), y - P(0.34f), x - P(0.34f), y - P(0.16f), vein);
            t.drawLine(x - P(0.90f), y + P(0.44f), x - P(0.28f), y + P(0.24f), vein);
            t.drawLine(x - P(0.62f), y - P(0.62f), x - P(0.30f), y - P(0.40f), vein);
            break;
        }
        case 1: {   // a face, mid-scream
            t.fillCircle(x, y, s + 1, BLACK);
            t.fillCircle(x, y, s, (uint16_t)0xFF4B);
            t.fillCircle(x, y + P(0.10f), P(0.94f), (uint16_t)0xF623);
            t.fillCircle(x, y - P(0.08f), P(0.86f), (uint16_t)0xFF4B);
            t.fillCircle(x - P(0.60f), y + P(0.28f), P(0.20f), (uint16_t)0xF540);
            t.fillCircle(x + P(0.60f), y + P(0.28f), P(0.20f), (uint16_t)0xF540);
            t.fillEllipse(x - P(0.40f), y - P(0.24f), P(0.22f) + 1, P(0.30f) + 1, BLACK);
            t.fillEllipse(x + P(0.40f), y - P(0.24f), P(0.22f) + 1, P(0.30f) + 1, BLACK);
            t.fillCircle(x - P(0.34f), y - P(0.34f), P(0.08f), WHITE);
            t.fillCircle(x + P(0.46f), y - P(0.34f), P(0.08f), WHITE);
            const uint16_t brow = (uint16_t)0x7A80;
            t.drawWideLine(x - P(0.66f), y - P(0.62f), x - P(0.18f), y - P(0.48f), P(0.13f) + 1, brow);
            t.drawWideLine(x + P(0.18f), y - P(0.48f), x + P(0.66f), y - P(0.62f), P(0.13f) + 1, brow);
            t.fillEllipse(x, y + P(0.46f), P(0.42f), P(0.34f), BLACK);
            t.fillEllipse(x, y + P(0.60f), P(0.24f), P(0.16f), (uint16_t)0xD189);
            t.fillRect(x - P(0.26f), y + P(0.16f), P(0.16f) + 1, P(0.13f) + 1, WHITE);
            t.fillRect(x + P(0.10f), y + P(0.16f), P(0.16f) + 1, P(0.13f) + 1, WHITE);
            t.fillCircle(x + P(0.92f), y - P(0.62f), P(0.13f), (uint16_t)0x7EBF);
            break;
        }
        case 2: {   // saucer, with an occupant
            const uint16_t beam = blend(BG, (uint16_t)0x7F96, 80);
            t.fillTriangle(x - P(0.28f), y + P(0.24f), x + P(0.62f), y + P(1.05f),
                           x - P(0.62f), y + P(1.05f), beam);
            t.fillTriangle(x - P(0.28f), y + P(0.24f), x + P(0.28f), y + P(0.24f),
                           x + P(0.62f), y + P(1.05f), beam);
            t.fillEllipse(x, y + P(0.06f), s + 1, P(0.34f) + 2, BLACK);
            t.fillEllipse(x, y + P(0.34f), P(0.80f), P(0.26f), (uint16_t)0x394C);
            t.fillEllipse(x, y + P(0.06f), s, P(0.34f), (uint16_t)0x7C55);
            t.fillEllipse(x, y - P(0.02f), P(0.96f), P(0.26f), (uint16_t)0xADBA);
            t.fillEllipse(x, y - P(0.08f), P(0.90f), P(0.16f), (uint16_t)0xD71E);
            t.fillCircle(x, y - P(0.34f), P(0.44f) + 1, BLACK);
            t.fillCircle(x, y - P(0.34f), P(0.44f), (uint16_t)0x2E9F);
            t.fillCircle(x, y - P(0.32f), P(0.36f), (uint16_t)0x9F9F);
            t.fillCircle(x, y - P(0.30f), P(0.17f), (uint16_t)0x1B4A);
            t.fillCircle(x - P(0.07f), y - P(0.36f), P(0.05f) + 1, BLACK);
            t.fillCircle(x + P(0.07f), y - P(0.36f), P(0.05f) + 1, BLACK);
            t.fillCircle(x - P(0.16f), y - P(0.48f), P(0.10f), WHITE);
            for (int k = -2; k <= 2; k++) {
                t.fillCircle(x + k * P(0.36f), y + P(0.16f), P(0.10f) + 1,
                             (k & 1) ? AMBER : PINK);
            }
            t.drawWideLine(x - P(0.30f), y + P(0.30f), x - P(0.42f), y + P(0.62f),
                           P(0.09f) + 1, (uint16_t)0x5B30);
            break;
        }
        case 3: {   // CRT television
            const uint16_t chassis = (uint16_t)0x8C54;
            const uint16_t hi      = (uint16_t)0xC63B;
            const uint16_t lo      = (uint16_t)0x5B0E;
            t.drawWideLine(x - P(0.26f), y - P(0.62f), x - P(0.86f), y - P(1.30f), 2, hi);
            t.drawWideLine(x + P(0.26f), y - P(0.62f), x + P(0.86f), y - P(1.30f), 2, hi);
            t.fillCircle(x - P(0.86f), y - P(1.30f), P(0.09f) + 1, WHITE);
            t.fillCircle(x + P(0.86f), y - P(1.30f), P(0.09f) + 1, WHITE);
            t.fillRect(x - P(0.62f), y + P(0.72f), P(0.20f) + 1, P(0.26f) + 1, lo);
            t.fillRect(x + P(0.42f), y + P(0.72f), P(0.20f) + 1, P(0.26f) + 1, lo);
            t.fillRect(x - s - 1, y - P(0.66f) - 1, 2 * s + 3, P(1.40f) + 3, BLACK);
            t.fillRect(x - s, y - P(0.66f), 2 * s, P(1.40f), chassis);
            t.fillRect(x - s, y - P(0.66f), 2 * s, P(0.14f) + 1, hi);
            t.fillRect(x - s, y + P(0.62f), 2 * s, P(0.12f) + 1, lo);
            t.fillRect(x - P(0.86f), y - P(0.52f), P(1.42f), P(1.08f), (uint16_t)0x1084);
            static const uint16_t BAR[5] = { 0, 0, 0, 0, 0 };
            (void)BAR;
            const uint16_t bars[5] = { PINK, AMBER, VAPOR_YELLOW, CYAN, GREEN };
            for (uint8_t k = 0; k < 5; k++) {
                t.fillRect(x - P(0.82f) + k * P(0.27f), y - P(0.48f),
                           P(0.25f) + 1, P(1.00f), bars[k]);
            }
            t.fillRect(x - P(0.82f), y - P(0.20f), P(1.35f), P(0.10f) + 1, WHITE);
            t.fillRect(x + P(0.56f), y - P(0.52f), P(0.30f), P(1.08f), chassis);
            t.fillCircle(x + P(0.76f), y - P(0.24f), P(0.13f) + 1, (uint16_t)0x39C9);
            t.fillCircle(x + P(0.76f), y - P(0.24f), P(0.07f), hi);
            t.fillCircle(x + P(0.76f), y + P(0.10f), P(0.13f) + 1, (uint16_t)0x39C9);
            t.fillCircle(x + P(0.76f), y + P(0.10f), P(0.07f), hi);
            for (uint8_t k = 0; k < 3; k++) {
                t.fillRect(x + P(0.66f), y + P(0.34f) + k * (P(0.09f) + 1),
                           P(0.22f), P(0.05f) + 1, lo);
            }
            break;
        }
        case 4: {   // burger
            const uint16_t bunTop = (uint16_t)0xF5AB;
            const uint16_t bunLo  = (uint16_t)0xDC87;
            t.fillEllipse(x, y - P(0.20f), s + 1, P(0.68f) + 1, BLACK);
            t.fillEllipse(x, y - P(0.20f), s, P(0.66f), bunTop);
            t.fillRect(x - s, y - P(0.20f), 2 * s, P(0.24f), bunLo);
            t.fillRect(x - s, y - P(0.36f), 2 * s, P(0.22f), bunTop);
            const float sx[5] = { -0.62f, -0.20f, 0.24f, 0.62f, 0.02f };
            const float sy[5] = { -0.62f, -0.72f, -0.68f, -0.56f, -0.50f };
            for (uint8_t k = 0; k < 5; k++) {
                t.fillEllipse(x + P(sx[k]), y + P(sy[k]), P(0.11f) + 1, P(0.07f) + 1,
                              (uint16_t)0xFF99);
            }
            const uint16_t lettuce = (uint16_t)0x3DEB;
            t.fillRect(x - P(1.02f), y - P(0.16f), P(2.04f), P(0.16f) + 1, lettuce);
            for (int k = -3; k <= 3; k++) t.fillCircle(x + k * P(0.30f), y - P(0.04f), P(0.15f), lettuce);
            t.fillEllipse(x, y + P(0.06f), P(0.94f), P(0.14f) + 1, (uint16_t)0xD9C5);
            t.fillEllipse(x, y + P(0.04f), P(0.72f), P(0.08f) + 1, (uint16_t)0xF30A);
            t.fillRect(x - P(0.90f), y + P(0.14f), P(1.80f), P(0.16f) + 1, (uint16_t)0xFE04);
            t.fillRect(x - P(0.58f), y + P(0.28f), P(0.20f), P(0.18f), (uint16_t)0xFE04);
            t.fillRect(x + P(0.34f), y + P(0.28f), P(0.20f), P(0.16f), (uint16_t)0xFE04);
            t.fillRect(x - P(0.94f), y + P(0.28f), P(1.88f), P(0.32f), (uint16_t)0x79E2);
            t.fillRect(x - P(0.94f), y + P(0.28f), P(1.88f), P(0.08f) + 1, (uint16_t)0x9A83);
            t.fillEllipse(x + P(0.74f), y + P(0.22f), P(0.22f), P(0.09f) + 1, (uint16_t)0x5589);
            t.fillEllipse(x, y + P(0.56f), P(0.94f) + 1, P(0.32f) + 1, BLACK);
            t.fillEllipse(x, y + P(0.54f), P(0.94f), P(0.30f), (uint16_t)0xE509);
            t.fillRect(x - P(0.94f), y + P(0.36f), P(1.88f), P(0.18f), (uint16_t)0xE509);
            break;
        }
        case 5: {   // pizza
            t.fillTriangle(x, y - s - 1, x - P(0.92f), y + P(0.84f),
                           x + P(0.92f), y + P(0.84f), BLACK);
            t.fillTriangle(x, y - P(1.02f), x - P(0.90f), y + P(0.82f),
                           x + P(0.90f), y + P(0.82f), (uint16_t)0xED88);
            t.fillTriangle(x, y - P(0.82f), x - P(0.72f), y + P(0.64f),
                           x + P(0.72f), y + P(0.64f), (uint16_t)0xC245);
            t.fillTriangle(x, y - P(0.66f), x - P(0.60f), y + P(0.52f),
                           x + P(0.60f), y + P(0.52f), (uint16_t)0xFE8C);
            t.fillTriangle(x, y - P(0.60f), x - P(0.34f), y + P(0.10f),
                           x + P(0.34f), y + P(0.10f), (uint16_t)0xFF32);
            t.fillEllipse(x, y + P(0.80f), P(0.94f), P(0.26f), (uint16_t)0xDCC8);
            t.fillRect(x - P(0.92f), y + P(0.66f), P(1.84f), P(0.16f) + 1, (uint16_t)0xDCC8);
            const float bx[3] = { -0.55f, 0.0f, 0.55f };
            for (uint8_t k = 0; k < 3; k++) {
                t.fillCircle(x + P(bx[k]), y + P(0.80f), P(0.09f) + 1, (uint16_t)0xAB44);
            }
            const float px[3] = {  0.00f, -0.28f,  0.30f };
            const float py[3] = { -0.20f,  0.26f,  0.22f };
            const float pr[3] = {  0.19f,  0.16f,  0.16f };
            for (uint8_t k = 0; k < 3; k++) {
                const int r = P(pr[k]) + 1;
                t.fillCircle(x + P(px[k]), y + P(py[k]), r, (uint16_t)0x88E3);
                t.fillCircle(x + P(px[k]), y + P(py[k]), (r * 72) / 100, (uint16_t)0xD1C5);
                t.fillCircle(x + P(px[k]) - (r * 28) / 100, y + P(py[k]) - (r * 28) / 100,
                             (r * 24) / 100, (uint16_t)0xF34A);
            }
            const float hx[3] = { -0.14f, 0.20f, -0.34f };
            const float hy[3] = {  0.50f, -0.44f, -0.10f };
            for (uint8_t k = 0; k < 3; k++) {
                t.fillEllipse(x + P(hx[k]), y + P(hy[k]), P(0.09f) + 1, P(0.05f) + 1,
                              (uint16_t)0x2C67);
            }
            break;
        }
        case 6: {   // toilet, lid down
            const uint16_t porc = (uint16_t)0xE75E;
            const uint16_t lit  = WHITE;
            const uint16_t shad = (uint16_t)0xBE1A;
            t.fillRect(x - P(0.78f), y - P(1.08f), P(1.56f), P(0.22f) + 2, BLACK);
            t.fillRect(x - P(0.76f), y - P(1.06f), P(1.52f), P(0.18f) + 1, porc);
            t.fillRect(x - P(0.76f), y - P(1.06f), P(1.52f), P(0.07f) + 1, lit);
            t.fillRect(x - P(0.76f), y - P(0.90f), P(1.52f), P(0.05f) + 1, shad);
            t.fillRect(x - P(0.68f), y - P(0.90f), P(1.36f), P(0.72f), BLACK);
            t.fillRect(x - P(0.66f), y - P(0.88f), P(1.32f), P(0.68f), porc);
            t.fillRect(x - P(0.66f), y - P(0.26f), P(1.32f), P(0.10f) + 1, shad);
            t.fillRect(x + P(0.50f), y - P(0.66f), P(0.26f), P(0.14f) + 1, (uint16_t)0xCD04);
            t.fillCircle(x - P(0.86f), y - P(0.60f), P(0.18f) + 1, lit);
            t.fillCircle(x - P(0.86f), y - P(0.60f), P(0.07f), shad);
            t.fillEllipse(x, y + P(0.14f), P(0.88f) + 1, P(0.48f) + 1, BLACK);
            t.fillEllipse(x, y + P(0.14f), P(0.88f), P(0.48f), porc);
            t.fillEllipse(x, y + P(0.06f), P(0.80f), P(0.40f), lit);
            t.fillEllipse(x, y + P(0.10f), P(0.62f), P(0.30f), (uint16_t)0x9518);
            t.fillEllipse(x, y + P(0.12f), P(0.50f), P(0.23f), (uint16_t)0x2CFB);
            t.fillEllipse(x - P(0.14f), y + P(0.06f), P(0.22f), P(0.09f) + 1, (uint16_t)0x8F1F);
            t.fillRect(x - P(0.32f), y + P(0.50f), P(0.64f), P(0.42f), BLACK);
            t.fillRect(x - P(0.30f), y + P(0.52f), P(0.60f), P(0.40f), (uint16_t)0xDF3D);
            t.fillRect(x - P(0.30f), y + P(0.52f), P(0.12f) + 1, P(0.40f), lit);
            t.fillEllipse(x, y + P(0.92f), P(0.56f), P(0.16f) + 1, porc);
            break;
        }
        default: {  // rubber duck
            const uint16_t body = (uint16_t)0xFE44;
            const uint16_t lit  = (uint16_t)0xFF0C;
            const uint16_t shad = (uint16_t)0xF540;
            t.fillEllipse(x - P(0.05f), y + P(0.66f), P(1.05f), P(0.22f) + 1,
                          blend(BG, (uint16_t)0x7E5F, 90));
            t.fillTriangle(x - P(0.78f), y + P(0.10f), x - P(1.24f), y - P(0.28f),
                           x - P(0.66f), y - P(0.16f), (uint16_t)0xFDA0);
            t.fillEllipse(x - P(0.08f), y + P(0.30f), P(0.94f) + 1, P(0.54f) + 1, BLACK);
            t.fillEllipse(x - P(0.08f), y + P(0.30f), P(0.94f), P(0.54f), body);
            t.fillEllipse(x - P(0.08f), y + P(0.16f), P(0.86f), P(0.36f), lit);
            t.fillEllipse(x - P(0.18f), y + P(0.30f), P(0.50f), P(0.28f), shad);
            for (int k = -2; k <= 2; k++) {
                t.fillCircle(x - P(0.18f) + k * P(0.17f), y + P(0.50f), P(0.10f) + 1, shad);
            }
            t.fillEllipse(x - P(0.22f), y + P(0.22f), P(0.34f), P(0.16f) + 1, (uint16_t)0xFE87);
            t.fillCircle(x + P(0.50f), y - P(0.42f), P(0.46f) + 1, BLACK);
            t.fillCircle(x + P(0.50f), y - P(0.42f), P(0.46f), body);
            t.fillCircle(x + P(0.44f), y - P(0.52f), P(0.34f), lit);
            t.fillRect(x + P(0.84f), y - P(0.38f), P(0.46f), P(0.22f) + 1, (uint16_t)0xFC62);
            t.fillRect(x + P(0.84f), y - P(0.24f), P(0.36f), P(0.11f) + 1, (uint16_t)0xDB00);
            t.fillCircle(x + P(1.02f), y - P(0.34f), P(0.04f) + 1, (uint16_t)0xA220);
            t.fillCircle(x + P(0.56f), y - P(0.56f), P(0.13f) + 1, BLACK);
            t.fillCircle(x + P(0.60f), y - P(0.60f), P(0.05f) + 1, WHITE);
            t.drawWideLine(x + P(0.44f), y - P(0.74f), x + P(0.68f), y - P(0.72f),
                           P(0.07f) + 1, (uint16_t)0xCC40);
            t.fillCircle(x + P(0.26f), y - P(0.26f), P(0.11f) + 1, (uint16_t)0xFCF6);
            break;
        }
    }
}

// A line clipped to the background's own band before it is drawn.
//
// The tunnel's rings are sized from a radius that deliberately runs past the
// corners -- that is what keeps geometry beyond the edges instead of a hole
// at the widest ring -- so a segment can leave the band entirely. TFT_eSPI
// clips to the PANEL, not to the strip the background was handed, and on the
// desk that strip stops above the buttons: a ring drew straight through
// FOCUS 25 and BACK, which have no fill of their own to hide it. Every other
// part of this scene already tests the band (the warp stars, the planets,
// the junk); the rings were the one that did not.
//
// Only y needs clipping. A point off the left or right edge is the library's
// business and it handles that.
static void bandLine(TFT_eSPI& t, int x0, int y0, int x1, int y1,
                     int yTop, int yBot, uint16_t col) {
    const int last = yBot - 1;
    if ((y0 < yTop && y1 < yTop) || (y0 > last && y1 > last)) return;
    if (y0 != y1) {
        // Both ends move to where the segment crosses, worked out from the
        // ORIGINAL endpoints: clipping one end first and then reading it
        // back to clip the other is how a clipped line ends up bent.
        const int ax0 = x0, ay0 = y0, ax1 = x1, ay1 = y1;
        auto at = [&](int yy) {
            return ax0 + (int)(((long)(ax1 - ax0) * (long)(yy - ay0)) / (long)(ay1 - ay0));
        };
        if      (y0 < yTop) { x0 = at(yTop); y0 = yTop; }
        else if (y0 > last) { x0 = at(last); y0 = last; }
        if      (y1 < yTop) { x1 = at(yTop); y1 = yTop; }
        else if (y1 > last) { x1 = at(last); y1 = last; }
    }
    t.drawLine(x0, y0, x1, y1, col);
}

namespace bgst_stars {
static const uint8_t NS = 72;     // warp stars
static const uint8_t NP = 2;      // planets
static const uint8_t NJ = 2;      // junk
struct State {
    float    sx[NS] = {}, sy[NS] = {}, sz[NS] = {};
    bool     starsInit = false;
    uint32_t warpNext = 0;
    float    warp = 1.0f;
    uint32_t tunLast  = 0;
    float    tunPhase = 0.0f, tunSpin = 0.0f;
    float    px_[NP] = {}, py_[NP] = {}, pvx[NP] = {};
    uint8_t  pr_[NP] = {}, ppal[NP] = {};
    bool     planetsInit = false;
    float    jx[NJ] = {}, jy[NJ] = {}, jz[NJ] = {};
    uint8_t  jkind[NJ] = {};
    bool     jlive[NJ] = {};
    bool     junkInit = false;
    uint32_t jNextAt = 0;
    uint32_t glitchAt = 0;
    bool     glitchInit = false;
};
}  // namespace bgst_stars

// The eye catch keeps per-slot bookkeeping beside the junk; a fresh junk
// field has nothing in flight, so it is cleared with it. Defined below.
static void bigEyesForget();

void drawStarfield(TFT_eSPI& t, uint32_t now, int yStart, int yEnd) {
#if defined(CYD)
    // Not built on CYD: five animated backdrops cost ~48 KB and the board has
    // no room in the OTA slot. Settings::backgroundSelectable() keeps this one
    // out of the picker and load() moves anyone saved onto it, so all this body
    // has left to do is keep the call sites compiling.
    drawFireflies(t, now, yStart, yEnd);
#else
    bgst_stars::State& bgS = bgState<bgst_stars::State>(BGS_STARS);
    const int w     = t.width();
    const int bandH = yEnd - yStart;
    if (bandH < 8) return;

    // The tube wanders rather than staring down a fixed pipe. Everything
    // else in the scene -- stars, planets, junk -- is projected from the
    // same centre, so the whole thing banks together.
    const float wob = (float)now / 2860.0f;
    const int   cx  = w / 2              + (int)(sinf(wob) * 14.0f);
    const int   cy  = yStart + bandH / 2 + (int)(cosf(wob * 1.29f) * 9.0f);
    // The rings take the band's shape: a little squashed on a landscape board,
    // a little tall on a portrait one. Past 8:5 tall -- the phone app, upright;
    // no board is that shape -- that stretched them into long thin ovals, so
    // there they stay round and run off the sides instead, like looking down
    // the same tube through a narrower window.
    const float aspect = (bandH * 5 > w * 8) ? 1.0f : (float)bandH / (float)w * 1.25f;
    const float maxR   = sqrtf((float)(w * w + bandH * bandH)) * 0.62f;

    // Flat clear. The old nebula gradient was ~190 dithered drawFastHLine
    // calls a frame for a wash that mostly read as murk; the tunnel below
    // gives the band its colour now, for a fraction of the pixels.
    t.fillRect(0, yStart, w, bandH, BG);

    // ---- warp stars, behind the tube ------------------------------------
    using bgst_stars::NS;
    auto& sx = bgS.sx; auto& sy = bgS.sy; auto& sz = bgS.sz;
    auto& starsInit = bgS.starsInit;
    auto& warpNext = bgS.warpNext;
    auto& warp = bgS.warp;
    if (!starsInit) {
        for (uint8_t i = 0; i < NS; i++) {
            sx[i] = (float)random(-200, 201);
            sy[i] = (float)random(-160, 161);
            sz[i] = (float)random(20, 420);
        }
        starsInit = true;
        warpNext  = now + (uint32_t)random(4000, 9000);
    }
    float targetWarp = 1.0f;
    if (now >= warpNext) {
        if (now < warpNext + 1900) targetWarp = 7.0f;
        else                       warpNext   = now + (uint32_t)random(6000, 14000);
    }
    warp += (targetWarp - warp) * 0.07f * s_animK;

    const float step = (1.4f + warp * 1.9f) * s_animK;
    for (uint8_t i = 0; i < NS; i++) {
        const float zPrev = sz[i];
        sz[i] -= step;
        if (sz[i] < 6.0f) {
            // Respawn once per logical frame, not once per frozen band, and
            // drop through so the fresh star is drawn in every window of the
            // frame (a frozen window would otherwise show it and this one not).
            if (s_animK > 0.0f) {
                sx[i] = (float)random(-200, 201);
                sy[i] = (float)random(-160, 161);
                sz[i] = (float)random(330, 430);
            } else {
                continue;
            }
        }
        const float k = 110.0f / sz[i];
        const int   x = cx + (int)(sx[i] * k);
        const int   y = cy + (int)(sy[i] * k);
        if (x < 0 || x >= w || y < yStart || y >= yEnd) continue;
        const float near = 1.0f - sz[i] / 430.0f;
        const uint8_t bri = (uint8_t)(70.0f + 185.0f * (near < 0.0f ? 0.0f : near));
        const uint16_t col = t.color565(bri, bri, bri > 235 ? 255 : bri + 20);
        if (warp > 1.6f) {
            const float kp = 110.0f / zPrev;
            t.drawLine(cx + (int)(sx[i] * kp), cy + (int)(sy[i] * kp), x, y, col);
        } else {
            t.drawPixel(x, y, col);
        }
    }

    // ---- the tube --------------------------------------------------------
    // Concentric rings, the whole stack scrolling outward, drawn as
    // OUTLINES: the filled version matches the reference more exactly but
    // repaints the whole band every frame, which is the cost the nebula
    // was already paying. Seven sides keeps it angular; a rounder tube
    // stops reading as facets and starts reading as circles.
    //
    // Two things have to stay continuous across the scroll or the tube
    // visibly flashes once per cycle:
    //
    //  * COLOUR. The blue/violet alternation is a period-2 pattern, so the
    //    scroll phase has to run over 2 rings, not 1. On a period-1 wrap
    //    the geometry ring i had is inherited by ring i+1, whose parity is
    //    the opposite -- so the entire tube inverted its colours every
    //    1.8s. Over a period of 2 the geometry passes to ring i+2, which
    //    has the same parity, and nothing changes at the seam.
    //
    //  * ROTATION. Giving each ring its own extra twist made a spiral, but
    //    the twist was keyed to the index too, so the same wrap snapped
    //    the whole tube round by 0.13 rad. Every ring now shares one
    //    rotation: concentric rather than spiralled, and seamless.
    //
    // Because the phase now travels two ring-widths, the outermost ring
    // shrinks to 55% of the band before it recycles. The loop starts two
    // rings further out so there is always geometry beyond the corners.
    static const uint8_t RINGS = 15;
    static const uint8_t SIDES = 7;
    // Both the outward scroll and the rotation ride the same warp the
    // stars do, so a burst accelerates the whole scene together instead of
    // the stars streaking past a tube that carries on at its own pace.
    //
    // That means accumulating rather than deriving from `now`: a phase
    // computed straight from the clock cannot change speed without also
    // jumping, because the value has to stay continuous while its
    // derivative changes. dt is clamped so a long stall (a scan, a screen
    // that blocked) cannot fling the tunnel forward on the next frame.
    auto& tunLast  = bgS.tunLast;
    auto& tunPhase = bgS.tunPhase; auto& tunSpin = bgS.tunSpin;
    // Advance only on the first window of a logical frame (s_animK is 0 on
    // the rest), or each band of a banded framebuffer would step the tunnel.
    if (s_animK > 0.0f) {
        uint32_t dt = (tunLast && now > tunLast) ? (now - tunLast) : 16u;
        if (dt > 100u) dt = 100u;
        tunLast = now;
        // warp rests at 1.0 and peaks near 7.0, so this is 1x at rest and
        // about 3.7x flat out -- the tube pulls, without outrunning the stars.
        const float rush = 0.55f + warp * 0.45f;
        tunPhase = fmodf(tunPhase + (float)dt * 0.00055f * rush, 2.0f);
        tunSpin += (float)dt * 0.000555f * rush;
    }
    const float phase = tunPhase;
    const float spin  = tunSpin;
    const float drift = sinf((float)now / 4000.0f) * 0.03f;

    for (int i = RINGS - 1; i >= -2; i--) {
        const float fi = (float)i + phase;
        const float r  = maxR * expf(-fi * 0.30f);
        if (r < 3.0f || r > maxR * 1.9f) continue;
        float d = fi / (float)RINGS;
        if (d < 0.0f) d = 0.0f;

        // Variant D: electric blue alternating with purple. The violet was
        // originally hue 0.74 at 55% value, which lands on (73,0,170) once
        // RGB332 has had it -- only two bits of blue and a red channel too
        // dark to survive, so it read as a dimmer blue rather than a
        // different hue. Pushing toward magenta and raising the value puts
        // red on a level that quantisation keeps: (146,0,170), which reads
        // as purple against the (0,0,255) rings.
        float rr, gg, bb;
        if (i & 1) hsv2rgb(0.66f + drift, 1.0f, 1.00f - d * 0.62f, rr, gg, bb);
        else       hsv2rgb(0.80f + drift, 1.0f, 0.72f - d * 0.42f, rr, gg, bb);
        const uint16_t col = t.color565((uint8_t)(rr * 255.0f),
                                        (uint8_t)(gg * 255.0f),
                                        (uint8_t)(bb * 255.0f));
        const int lw = (int)(4.2f * (1.0f - d));
        const float rot = spin;

        int px = cx + (int)(cosf(rot) * r);
        int py = cy + (int)(sinf(rot) * r * aspect);
        for (uint8_t k = 1; k <= SIDES; k++) {
            const float a = rot + (float)k * (6.2831853f / SIDES);
            const int nx = cx + (int)(cosf(a) * r);
            const int ny = cy + (int)(sinf(a) * r * aspect);
            // NOT drawWideLine: that is TFT_eSPI's anti-aliased wedge
            // routine, which alpha-blends every pixel it touches. With
            // 15 rings x 7 sides it measured 69ms of drawing per frame,
            // three times the entire rest of the scene. Parallel
            // Bresenham lines give the same visual weight for a small
            // fraction of that. Offset across the segment's minor axis
            // so near-vertical edges actually thicken.
            if (lw >= 2) {
                const bool horiz = (nx - px) * (nx - px) >= (ny - py) * (ny - py);
                for (int o = 0; o < lw; o++) {
                    const int d = o - lw / 2;
                    if (horiz) bandLine(t, px, py + d, nx, ny + d, yStart, yEnd, col);
                    else       bandLine(t, px + d, py, nx + d, ny, yStart, yEnd, col);
                }
            } else {
                bandLine(t, px, py, nx, ny, yStart, yEnd, col);
            }
            px = nx; py = ny;
        }
    }

    // ---- planets ---------------------------------------------------------
    // Drawn as horizontal chords rather than stacked circles: one span per
    // row means the bands and the terminator come out of the same loop,
    // and a planet costs about 2r line draws instead of a pile of fills.
    using bgst_stars::NP;
    auto& px_ = bgS.px_; auto& py_ = bgS.py_; auto& pvx = bgS.pvx;
    auto& pr_ = bgS.pr_; auto& ppal = bgS.ppal;
    auto& planetsInit = bgS.planetsInit;
    if (!planetsInit) {
        for (uint8_t i = 0; i < NP; i++) {
            px_[i]  = (float)random(0, w);
            py_[i]  = (float)(yStart + random(bandH / 6, bandH * 5 / 6));
            pvx[i]  = 0.10f + (float)random(0, 12) / 100.0f;
            pr_[i]  = (uint8_t)random(8, 20);
            ppal[i] = (uint8_t)random(0, 3);
        }
        planetsInit = true;
    }
    static const uint8_t PAL[3][9] = {
        { 200,106, 60,  224,138, 74,  168, 80, 44 },   // rust
        {  70,120,190,   96,160,220,   48, 84,150 },   // ice
        { 150, 90,180,  186,124,214,  110, 58,140 },   // violet
    };
    for (uint8_t i = 0; i < NP; i++) {
        px_[i] += pvx[i] * s_animK;
        if (s_animK > 0.0f && px_[i] - pr_[i] > (float)w) {
            px_[i]  = -(float)pr_[i] - 2.0f;
            py_[i]  = (float)(yStart + random(bandH / 6, bandH * 5 / 6));
            pr_[i]  = (uint8_t)random(8, 20);
            pvx[i]  = 0.10f + (float)random(0, 12) / 100.0f;
            ppal[i] = (uint8_t)random(0, 3);
        }
        const int   R  = pr_[i];
        const int   ox = (int)px_[i];
        const int   oy = (int)py_[i];
        if (oy - R < yStart || oy + R >= yEnd) continue;
        const uint8_t* p = PAL[ppal[i]];
        for (int dy = -R; dy <= R; dy++) {
            const int hw = (int)sqrtf((float)(R * R - dy * dy));
            if (hw < 1) continue;
            // Three latitude bands, picked by row.
            const int b = ((dy + R) * 3) / (2 * R + 1);
            const uint16_t lit = t.color565(p[b * 3], p[b * 3 + 1], p[b * 3 + 2]);
            t.drawFastHLine(ox - hw, oy + dy, hw * 2 + 1, lit);
            // Terminator: the trailing third falls into shadow.
            const int sw = (hw * 2 + 1) / 3;
            if (sw > 0) {
                const uint16_t dark = t.color565(p[b * 3] / 3, p[b * 3 + 1] / 3, p[b * 3 + 2] / 3);
                t.drawFastHLine(ox + hw - sw, oy + dy, sw, dark);
            }
        }
    }

    // ---- junk ------------------------------------------------------------
    // Rare arrivals rather than a permanent crowd: at most two on screen,
    // one turning up every 4-7 seconds, flying out of the vanishing point
    // straight at the viewer. Five of them milling about was both busier
    // than the scene wanted and, measured on hardware, about 14ms a frame.
    using bgst_stars::NJ;
    auto& jx = bgS.jx; auto& jy = bgS.jy; auto& jz = bgS.jz;
    auto& jkind = bgS.jkind;
    auto& jlive = bgS.jlive;
    auto& junkInit = bgS.junkInit;
    auto& jNextAt = bgS.jNextAt;
    if (!junkInit) {
        for (uint8_t i = 0; i < NJ; i++) jlive[i] = false;
        bigEyesForget();
        jNextAt  = now + (uint32_t)random(1500, 4000);
        junkInit = true;
    }
    if (now >= jNextAt) {
        for (uint8_t i = 0; i < NJ; i++) {
            if (jlive[i]) continue;
            // Just off the vanishing point, so it grows out of the tube
            // rather than fading in somewhere arbitrary.
            // Spawn on a ring, never near dead centre. A piece with a
            // small offset flies straight down the barrel at the viewer
            // and never clears the middle of the screen; giving every
            // one a real radial offset means they all peel outward and
            // leave by an edge.
            const float a   = (float)random(0, 628) / 100.0f;
            const float rad = (float)random(42, 88);
            jz[i]    = 300.0f;
            jx[i]    = cosf(a) * rad;
            jy[i]    = sinf(a) * rad * 0.78f;
            jkind[i] = (uint8_t)random(0, JUNK_KINDS);
            jlive[i] = true;
            break;
        }
        jNextAt = now + (uint32_t)random(6500, 11000);
    }
    for (uint8_t i = 0; i < NJ; i++) {
        if (!jlive[i]) continue;
        // Closing at a constant rate is the wrong curve: apparent size
        // goes as 1/z, so a piece stays a speck for most of its flight
        // and is only briefly big. Making the step proportional to the
        // remaining distance flips that -- it rushes out of the
        // vanishing point, then slows as it fills out, spending roughly
        // 40% of its life small and 60% large and heading for an edge.
        jz[i] -= (0.030f * jz[i] + 0.35f) * (1.0f + warp * 0.5f) * s_animK;
        if (jz[i] < 6.0f) { jlive[i] = false; bigEyeGone((int8_t)i); continue; }
        const float k = 110.0f / jz[i];
        const int   x = cx + (int)(jx[i] * k);
        const int   y = cy + (int)(jy[i] * k);
        int s = (int)(60.0f * k);
        if (s < 2)  s = 2;
        if (s > 52) s = 52;
        if (x + s < 0 || x - s >= w || y + s < yStart || y - s >= yEnd) {
            // Gone past an edge: retire it now so the next arrival can
            // use the slot, rather than tracking an invisible object.
            if (jz[i] < 120.0f) { jlive[i] = false; bigEyeGone((int8_t)i); }
            continue;
        }
        // Kind 0 is the eyeball, and it is catchable -- but only once it is
        // close enough to be a fair target. A two-pixel speck at the
        // vanishing point is not something anyone could deliberately hit, so
        // it is neither tappable nor counted as one that got away.
        if (jkind[i] == 0 && s >= EYE_CATCH_MIN_R) publishBigEye(x, y, s, (int8_t)i, now);
        drawJunk(t, jkind[i], x, y, s, now);
    }
    drawEyeCatchFx(t, now);

    // ---- channel change ---------------------------------------------------
    auto& glitchAt = bgS.glitchAt;
    auto& glitchInit = bgS.glitchInit;
    if (!glitchInit) { glitchAt = now + (uint32_t)random(6000, 14000); glitchInit = true; }
    if (s_animK > 0.0f && now >= glitchAt && now < glitchAt + 240) {
        for (int k = 0; k < 5; k++) {
            const int gy  = yStart + (int)random(0, bandH - 6);
            const int gh  = (int)random(2, 7);
            const int off = (int)random(-20, 21);
            t.fillRect(off, gy, w, gh,
                       blend(BG, (random(0, 2) ? CYAN : VAPOR_PINK), (uint16_t)random(90, 190)));
        }
    } else if (now >= glitchAt + 240) {
        glitchAt = now + (uint32_t)random(8000, 18000);
    }
#endif
}

// TFT_eSPI has fillTriangle but no polygon fill, and a wing lobe is an
// 18-vertex shape. Fanning it into triangles costs ~16 fillTriangle calls
// per wing, and each of those runs its own scanline pass over a bounding
// box that overlaps its neighbours'. One scanline pass over the whole
// polygon is a single drawFastHLine per row instead -- about 30 row fills
// for a wing, and a row fill is the cheapest thing the sprite can do.
//
// Even-odd rule, so a wing that curls back over itself still fills
// correctly. MAXHIT is generous: the curled variants cross a scanline
// four times at most.

// ---- scene slice: FLYING TOASTERS ---------------------------------------------
static void fillPoly(TFT_eSPI& t, const int16_t* xs, const int16_t* ys,
                     uint8_t n, uint16_t col) {
    if (n < 3) return;
    int16_t ymin = ys[0], ymax = ys[0];
    for (uint8_t i = 1; i < n; i++) {
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
    }
    static const uint8_t MAXHIT = 12;
    for (int16_t y = ymin; y <= ymax; y++) {
        int16_t xh[MAXHIT];
        uint8_t hits = 0;
        for (uint8_t i = 0; i < n && hits < MAXHIT; i++) {
            const uint8_t j = (uint8_t)((i + 1) % n);
            const int16_t y1 = ys[i], y2 = ys[j];
            if ((y1 <= y && y2 > y) || (y2 <= y && y1 > y)) {
                xh[hits++] = (int16_t)(xs[i] +
                    (int32_t)(y - y1) * (xs[j] - xs[i]) / (y2 - y1));
            }
        }
        for (uint8_t a = 1; a < hits; a++) {          // tiny insertion sort
            const int16_t v = xh[a];
            int8_t b = (int8_t)a - 1;
            while (b >= 0 && xh[b] > v) { xh[b + 1] = xh[b]; b--; }
            xh[b + 1] = v;
        }
        for (uint8_t a = 0; (uint8_t)(a + 1) < hits; a += 2)
            t.drawFastHLine(xh[a], y, xh[a + 1] - xh[a] + 1, col);
    }
}

// Wing width along its length, sampled at the 9 points the wing is built
// from. Baked rather than evaluated because the real curve is
// (1-t^5)^0.45 * (0.4 + 0.6*min(1, t/0.3)), and two powf() calls per point
// per wing per sprite per frame is a lot of transcendental for a shape
// that never changes. The profile holds its width through the middle and
// drops only at the very end -- a width that falls off linearly gives a
// spike, and the tip has to read as rounded.
static const float WING_PROFILE[9] = {
    0.400f, 0.650f, 0.900f, 0.997f, 0.986f, 0.956f, 0.885f, 0.724f, 0.0f
};

// One rounded bird wing: a curved lobe with a few feather divisions drawn
// back onto it. It beats by swinging about the shoulder, which is what a
// bird does -- a wing that only slides up and down reads as being dragged.
void drawWing(TFT_eSPI& t, float sx, float sy, float len, float angDeg,
              float flap, float width, uint8_t ndiv,
              uint16_t body, uint16_t edge, float curl, float lift,
              uint16_t shade) {
    static const uint8_t N = 8;
    const float step = len / (float)N;
    const float da   = curl * 60.0f * 0.017453293f / (float)N;
    float a  = (angDeg + flap * lift) * 0.017453293f;
    float px = sx, py = sy;

    int16_t tx[N + 1], ty[N + 1], bx[N + 1], by[N + 1];
    int16_t cx[N + 1], cy[N + 1];
    for (uint8_t i = 0; i <= N; i++) {
        const float wgt = WING_PROFILE[i] * width * len;
        const float nx = -sinf(a), ny = cosf(a);
        cx[i] = (int16_t)px;              cy[i] = (int16_t)py;
        tx[i] = (int16_t)(px + nx * wgt * 0.58f);
        ty[i] = (int16_t)(py + ny * wgt * 0.58f);
        bx[i] = (int16_t)(px - nx * wgt * 0.44f);
        by[i] = (int16_t)(py - ny * wgt * 0.44f);
        px += cosf(a) * step;
        py += sinf(a) * step;
        a  += da;
    }

    int16_t hx[2 * (N + 1)], hy[2 * (N + 1)];
    uint8_t n = 0;
    for (uint8_t i = 0; i <= N; i++)      { hx[n] = tx[i]; hy[n] = ty[i]; n++; }
    for (int8_t i = (int8_t)N; i >= 0; i--) { hx[n] = bx[i]; hy[n] = by[i]; n++; }
    fillPoly(t, hx, hy, n, body);

    for (uint8_t i = 0; i < n; i++) {
        const uint8_t j = (uint8_t)((i + 1) % n);
        t.drawLine(hx[i], hy[i], hx[j], hy[j], edge);
    }
    // Shade whichever edge actually ends up LOWER on screen, rather than
    // always the same array. The flock only ever wears wings on one flank
    // so this never showed there, but Potsy wears a mirrored pair -- and
    // mirroring flips the sign of the normal, which swaps which of top/bot
    // is the lower edge. A fixed choice therefore put the shadow under one
    // wing and over the other, which reads as one wing being upside down.
    const bool shadeTop = ty[N / 2] > by[N / 2];
    const int16_t* sxArr = shadeTop ? tx : bx;
    const int16_t* syArr = shadeTop ? ty : by;

    // 2*(N+1), not N+3. The shade polygon walks the centreline out and the
    // shaded edge back, so it holds two runs of (N-1) points -- 14 at N=8,
    // where N+3 is 11. The three-entry overflow ran off the end of shx into
    // shy, so three coordinates became garbage and fillPoly drew spans to
    // wherever they landed: stray white lines trailing off the wings.
    int16_t shx[2 * (N + 1)], shy[2 * (N + 1)];
    uint8_t sn = 0;
    for (uint8_t i = 2; i <= N; i++) { shx[sn] = cx[i]; shy[sn] = cy[i]; sn++; }
    for (int8_t i = (int8_t)N; i >= 2; i--) { shx[sn] = sxArr[i]; shy[sn] = syArr[i]; sn++; }
    fillPoly(t, shx, shy, sn, shade);

    for (uint8_t d = 1; d <= ndiv; d++) {
        uint8_t i0 = (uint8_t)((float)N * (0.26f + 0.16f * (float)d));
        uint8_t i1 = (uint8_t)(i0 + 2);
        if (i1 > N) i1 = N;
        if (i1 <= i0) break;
        t.drawLine(cx[i0], cy[i0], sxArr[i1], syArr[i1], edge);
    }
}

// HIGH SWEEP: chrome body, two slots, and rounded wings mounted on the
// SIDES -- far wing, then the body, then the near wing, so the body sits
// between them the way a bird's does. Shoulders are set high and both
// wings sweep upward, which is the posture that reads most like a bird
// rather than a box with fins.
//
// The chrome ramp is chosen by what it QUANTISES to, not by how it looks
// unquantised. RGB332 gives blue only four levels, so an obvious-looking
// chrome like (200,205,228) lands on (219,219,255) -- lavender. These sit
// on (182,182,170), the closest neutral available at this lightness.
static void drawToasterAt(TFT_eSPI& t, int x, int y, uint32_t now, uint16_t bodyCol, float scale) {
    auto S = [scale](float v) { return v * scale; };
    const int bw = (int)S(44.0f), bh = (int)S(30.0f);

    const uint16_t chHi  = (uint16_t)0xFFDF;
    // Shade toward a dark BLUE, not toward BG. RGB332 has no neutral
    // mid-grey: anything around 100-130 brightness has its blue snap down
    // to 85 while red and green hold at 109, giving (109,109,85) -- olive,
    // which is the exact cast this sprite exists to avoid. Blending
    // toward BG measured (146,146,170), (109,109,85), (36,36,0): two of
    // the three shade tones were olive. Carrying blue through the blend
    // keeps them on (146,146,170) and (109,109,170), and a slightly cool
    // chrome is right where a warm one is simply wrong.
    const uint16_t shadeTo = (uint16_t)0x3195;
    const uint16_t chMid = blend(bodyCol, shadeTo, 70);
    const uint16_t chLo  = blend(bodyCol, shadeTo, 130);
    const uint16_t chDk  = blend(bodyCol, shadeTo, 200);
    // (52,52,60) quantises to (36,36,0) -- a dark olive keyline round a
    // chrome body. Blue needs to clear 64 to land on 85 at all.
    const uint16_t edge  = (uint16_t)0x31AC;
    const uint16_t slot  = (uint16_t)0x1083;
    const uint16_t glow  = (uint16_t)0x92C3;
    const uint16_t glow2 = (uint16_t)0x6982;
    const uint16_t wh    = (uint16_t)0xFFFF;
    const uint16_t wh3   = (uint16_t)0xAD77;

    // 500 ms beat, offset per sprite so a flock does not pulse in unison.
    const float flap = sinf((float)((now + (uint32_t)x * 37u) % 500u) / 500.0f * 6.2831853f);

    // The flock climbs up and to the RIGHT (see drawFlyingToasters), so the
    // sprite has to face that way -- wings trailing behind on the left, the
    // lever on the leading edge. The art was authored facing left, matching
    // the source animation, so everything below is mirrored about the body
    // centre: an x becomes (x + bw - x), an angle becomes (180 - angle),
    // and the wing curl becomes its own negative.
    //
    // The far wing is deliberately NOT a straight mirror of the near one.
    // Mirrored literally it pointed up-and-FORWARD, ahead of the leading
    // edge, which read as a wing being shoved through the air rather than
    // one holding the toaster up. It now sits further back along the body
    // and sweeps up-and-back, so it reads as the far wing seen past the
    // shell instead of a second wing on the wrong side.
    //
    // Both wings take the SAME flap sign. Opposite signs made them
    // scissor -- spreading apart and closing again -- because the lift
    // term is added to each wing's own base angle, and the two base
    // angles already point different ways. Same sign walks both toward
    // 270 degrees together, which is a bird beating rather than a pair
    // of shears.
    drawWing(t, x + bw - S(13), y + S(15.5f), S(28), 248.0f, flap, 0.47f, 3,
             wh, wh3, -0.55f, 20.0f);

    t.fillRoundRect(x, y, bw, bh, (int)S(8), bodyCol);
    t.fillRect(x + (int)S(4), y + bh - (int)S(9),  bw - (int)S(8),  (int)S(4), chMid);
    t.fillRect(x + (int)S(4), y + bh - (int)S(5),  bw - (int)S(8),  (int)S(3), chLo);
    t.fillRect(x + (int)S(7), y + bh - (int)S(16), bw - (int)S(15), (int)S(2), chHi);

    // Two slots, running straight across. The body is drawn axis-aligned,
    // so its side edges are vertical and the slots have to be exactly
    // perpendicular to them -- the earlier slant was borrowed from the
    // source's 3/4 view and read as a mistake against straight sides.
    // Axis-aligned also means these are plain rects rather than polygons:
    // four fillRect instead of four scanline fills.
    for (uint8_t i = 0; i < 2; i++) {
        const int yy = y + (int)S(5.0f + (float)i * 7.0f);
        t.fillRect(x + (int)S(9),  yy,             bw - (int)S(17), (int)S(4), slot);
        t.fillRect(x + (int)S(11), yy + (int)S(1), bw - (int)S(21), (int)S(2),
                   i ? glow2 : glow);
    }

    t.fillRect(x + bw - (int)S(7), y + bh - (int)S(16), (int)S(4), (int)S(10), chDk);
    t.fillRect(x + bw - (int)S(6), y + bh - (int)S(15), (int)S(2), (int)S(8),  slot);

    // Against a black field an unedged chrome body has no silhouette at
    // all -- it just fades out along the bottom.
    t.drawRoundRect(x, y, bw, bh, (int)S(8), edge);

    drawWing(t, x + bw - S(17), y + S(16.5f), S(35), 214.0f, flap, 0.51f, 3,
             wh, wh3, -0.55f, 20.0f);
}

// A slice of toast, flying under its own power just like the toasters --
// the signature After Dark gag. INNER CRUMB: the source draws it as an
// isometric slab with real crust thickness, not as the upright rounded
// square this used to be. Two flat tones for the face (crust rim, pale
// middle) rather than a gradient, which would band in RGB332.
//
// x,y is the top-left of the whole slab including its thickness.
static void drawToastAt(TFT_eSPI& t, int x, int y, uint32_t now, bool hasFace,
                        float scale, bool burnt) {
    auto S = [scale](float v) { return v * scale; };
    const float hw = S(26.0f), hh = S(14.0f), th = S(7.0f);
    const float cx = x + hw, cy = y + hh;

    // Every so often one comes out cremated -- straight from the original,
    // where a blackened slice turns up among the golden ones. The burnt
    // ramp is picked for RGB332 the same way the chrome was: (120,90,20)
    // lands on (109,73,0) and (80,50,15) on (73,36,0), both real browns,
    // where an obvious-looking charcoal would collapse to flat black and
    // lose the slab's faces entirely.
    const uint16_t top   = burnt ? (uint16_t)0x7AC2 : (uint16_t)0xEDEF;
    const uint16_t crumb = burnt ? (uint16_t)0x9383 : (uint16_t)0xF6B3;
    const uint16_t crust = burnt ? (uint16_t)0x5181 : (uint16_t)0xC427;
    const uint16_t edge  = burnt ? (uint16_t)0x2861 : (uint16_t)0x92C4;

    int16_t px[4], py[4];
    // Front-left crust wall, then front-right: the two faces you can see.
    px[0] = (int16_t)(cx - hw); py[0] = (int16_t)cy;
    px[1] = (int16_t)cx;        py[1] = (int16_t)(cy + hh);
    px[2] = (int16_t)cx;        py[2] = (int16_t)(cy + hh + th);
    px[3] = (int16_t)(cx - hw); py[3] = (int16_t)(cy + th);
    fillPoly(t, px, py, 4, edge);

    px[0] = (int16_t)cx;        py[0] = (int16_t)(cy + hh);
    px[1] = (int16_t)(cx + hw); py[1] = (int16_t)cy;
    px[2] = (int16_t)(cx + hw); py[2] = (int16_t)(cy + th);
    px[3] = (int16_t)cx;        py[3] = (int16_t)(cy + hh + th);
    fillPoly(t, px, py, 4, crust);

    // Top face, then the pale crumb inset -- the two-tone that actually
    // says "bread" rather than "gold tile".
    px[0] = (int16_t)cx;        py[0] = (int16_t)(cy - hh);
    px[1] = (int16_t)(cx + hw); py[1] = (int16_t)cy;
    px[2] = (int16_t)cx;        py[2] = (int16_t)(cy + hh);
    px[3] = (int16_t)(cx - hw); py[3] = (int16_t)cy;
    fillPoly(t, px, py, 4, top);

    px[0] = (int16_t)cx;              py[0] = (int16_t)(cy - hh + S(4));
    px[1] = (int16_t)(cx + hw - S(8)); py[1] = (int16_t)cy;
    px[2] = (int16_t)cx;              py[2] = (int16_t)(cy + hh - S(4));
    px[3] = (int16_t)(cx - hw + S(8)); py[3] = (int16_t)cy;
    fillPoly(t, px, py, 4, crumb);

    t.drawLine((int)cx, (int)(cy - hh), (int)(cx + hw), (int)cy, edge);
    t.drawLine((int)(cx + hw), (int)cy, (int)cx, (int)(cy + hh), edge);
    t.drawLine((int)cx, (int)(cy + hh), (int)(cx - hw), (int)cy, edge);
    t.drawLine((int)(cx - hw), (int)cy, (int)cx, (int)(cy - hh), edge);

    // A thread of smoke off a burnt one, drifting and thinning as it
    // rises. Phase is keyed off x so two burnt slices never smoke in step.
    if (burnt) {
        for (uint8_t k = 0; k < 5; k++) {
            const float up = (float)k * S(3.5f);
            const float sway = sinf((float)now / 240.0f + (float)k * 0.9f
                                    + (float)x * 0.13f) * S(2.6f) * ((float)k * 0.35f);
            const uint16_t a = (uint16_t)(120 - k * 22);
            t.drawPixel((int)(cx + sway), (int)(cy - hh - up), blend(BG, WHITE, a));
        }
    }

    // The fan-favourite face, kept for the minority of slices that already
    // got one, now sitting on the crumb panel.
    if (hasFace) {
        const uint16_t ink = (uint16_t)0x3921;
        t.fillRect((int)(cx - S(7)), (int)(cy - S(3)), (int)S(3), (int)S(3), ink);
        t.fillRect((int)(cx + S(4)), (int)(cy - S(3)), (int)S(3), (int)S(3), ink);
        if (sinf((float)now / 500.0f + (float)x) > 0.0f) {
            t.drawLine((int)(cx - S(5)), (int)(cy + S(5)),
                       (int)(cx + S(5)), (int)(cy + S(5)), ink);
        } else {
            t.fillRect((int)(cx - S(2)), (int)(cy + S(3)), (int)S(4), (int)S(4), ink);
        }
    }
}

// Boris, Berkeley Systems' cat and the deepest cut in the whole After Dark
// catalogue -- he turned up across several of their modules. He drifts
// through batting at a slice of toast that travels just ahead of him, so
// the gag is self-contained rather than needing him to find real toast to
// interact with.
//
// Drawn as a side-on silhouette in two greys: at this size a cat reads by
// outline alone -- ears, back, haunch, tail -- and any interior detail
// beyond eyes and a nose just turns him into a smudge.
static void drawBorisAt(TFT_eSPI& t, int x, int y, uint32_t now, float scale, bool swipe) {
    auto S = [scale](float v) { return (int)(v * scale + 0.5f); };
    const uint16_t furD = (uint16_t)0x630E;
    const uint16_t furL = (uint16_t)0x94B5;
    const uint16_t eye  = (uint16_t)0xD72B;
    const uint16_t pink = (uint16_t)0xE474;

    // Tail: a swishing arc behind him, three segments so it curls.
    const float sw = sinf((float)now / 300.0f) * 0.55f;
    int tx0 = x + S(4), ty0 = y + S(17);
    for (uint8_t k = 0; k < 3; k++) {
        const float a = 3.3f + sw * (float)(k + 1) * 0.4f;
        const int nx = tx0 - (int)(cosf(a) * S(7));
        const int ny = ty0 - (int)(sinf(a) * S(7));
        t.drawLine(tx0, ty0, nx, ny, furD);
        t.drawLine(tx0, ty0 + 1, nx, ny + 1, furD);
        tx0 = nx; ty0 = ny;
    }

    // Body and haunch.
    t.fillRoundRect(x + S(4), y + S(10), S(24), S(12), S(5), furD);
    t.fillRoundRect(x + S(3), y + S(12), S(11), S(11), S(5), furL);
    // Head, with the ears as two triangles off the top.
    t.fillRoundRect(x + S(23), y + S(4), S(14), S(12), S(5), furL);
    t.fillTriangle(x + S(24), y + S(6), x + S(26), y + S(-1), x + S(30), y + S(5), furL);
    t.fillTriangle(x + S(32), y + S(5), x + S(36), y + S(-1), x + S(37), y + S(6), furL);
    t.fillTriangle(x + S(26), y + S(5), x + S(27), y + S(1),  x + S(29), y + S(5), pink);
    t.fillTriangle(x + S(33), y + S(5), x + S(35), y + S(1),  x + S(36), y + S(6), pink);
    // Eyes and nose.
    t.fillRect(x + S(27), y + S(8), S(3), S(3), eye);
    t.fillRect(x + S(33), y + S(8), S(3), S(3), eye);
    t.drawPixel(x + S(37), y + S(12), pink);

    // Front paw: tucked while drifting, thrown forward on the swipe.
    if (swipe) {
        t.fillRoundRect(x + S(34), y + S(13), S(12), S(5), S(2), furL);
        t.fillRect(x + S(45), y + S(13), S(2), S(2), pink);
    } else {
        t.fillRoundRect(x + S(24), y + S(18), S(9), S(5), S(2), furL);
    }
    // Back leg.
    t.fillRoundRect(x + S(6), y + S(19), S(9), S(5), S(2), furL);
}

// The lil guy, walking the same line the Mowin' Man does. He was drawn for a
// background that got shelved, and this is the whole of him that survived --
// eight frames of a walk cycle in flash (see lil_guy.h) and a cameo once every
// five minutes.
//
// Two device pixels per art pixel, drawn as fillRect: at 10x10 art that is at
// most a hundred small fills, and only while he is actually on screen. The
// frame comes off the clock rather than off a frame counter, because 80 ms is
// slower than this board's own frame time and a counter would run him at
// whatever speed the rest of the scene happened to be managing.
void drawLilGuy(TFT_eSPI& t, int x, int baseY, uint32_t now, uint8_t scale, bool flip = false) {
    static const uint16_t PAL[4] = { 0, 0, 0, 0 };
    (void)PAL;
    const uint16_t hair = (uint16_t)0x07FE;
    const uint16_t skin = (uint16_t)0xFE9E;
    const uint16_t body = (uint16_t)0xBB3F;
    const uint8_t  f    = (uint8_t)((now / 80u) % LILGUY_FRAMES);
    const int      s    = scale ? scale : 2;
    const int      top  = baseY - LILGUY_H * s;
    for (uint8_t y = 0; y < LILGUY_H; y++) {
        const uint32_t row = LILGUY[f * LILGUY_H + y];
        for (uint8_t xx = 0; xx < LILGUY_W; xx++) {
            const uint8_t c = (uint8_t)((row >> (xx * 2)) & 3u);
            if (!c) continue;
            // The art faces right, so travelling left is the mirrored column.
            const uint8_t dx = flip ? (uint8_t)(LILGUY_W - 1 - xx) : xx;
            t.fillRect(x + dx * s, top + y * s, s, s,
                       (c == 1) ? hair : (c == 2) ? skin : body);
        }
    }
}

// Mowin' Man, from the module of the same name -- a small figure who walks
// the bottom edge pushing a mower. The original mowed the desktop; there
// is no desktop here, so he mows a strip of grass that grows back behind
// him, which is the same joke without needing something to destroy.
static void drawMowinManAt(TFT_eSPI& t, int x, int baseY, uint32_t now, float scale) {
    auto S = [scale](float v) { return (int)(v * scale + 0.5f); };
    const uint16_t skin  = (uint16_t)0xEDD1;
    const uint16_t shirt = (uint16_t)0x43D9;
    const uint16_t trous = (uint16_t)0x39EB;
    const uint16_t mower = (uint16_t)0xC9E6;
    const uint16_t metal = (uint16_t)0x94B5;

    // Legs alternate on a walk cycle; the body bobs with it.
    const bool step = ((now / 180u) & 1u) != 0;
    const int bob = step ? 0 : S(1);

    t.fillRect(x + S(6), baseY - S(9) + bob,  S(3), S(9), trous);
    t.fillRect(x + (step ? S(10) : S(3)), baseY - S(9) + bob, S(3), S(9), trous);
    t.fillRoundRect(x + S(4), baseY - S(19) + bob, S(10), S(11), S(3), shirt);
    t.fillRect(x + S(13), baseY - S(17) + bob, S(7), S(3), skin);        // arms out to the handle
    t.fillCircle(x + S(9), baseY - S(22) + bob, S(4), skin);
    t.fillRect(x + S(5), baseY - S(26) + bob, S(9), S(3), (uint16_t)0x2947);

    // Mower: handle up to his hands, deck on the ground, wheels.
    t.drawLine(x + S(19), baseY - S(16) + bob, x + S(27), baseY - S(4), metal);
    t.drawLine(x + S(20), baseY - S(16) + bob, x + S(28), baseY - S(4), metal);
    t.fillRoundRect(x + S(21), baseY - S(7), S(14), S(6), S(2), mower);
    t.fillCircle(x + S(23), baseY - S(1), S(2), trous);
    t.fillCircle(x + S(33), baseY - S(1), S(2), trous);
}

// Defined further down, next to backgroundTap() which consumes it.
static void publishGoldToaster(int cx, int cy, int hw, int hh, uint32_t now);
static void publishFlockToaster(uint8_t i, int cx, int cy, int hw, int hh, uint32_t now);
static int8_t s_flockTaken = -1;     // a toaster tapped three times, to be dropped from the flock

namespace bgst_toast {
static const uint8_t N = 5 * SQW_BG_DENSITY;     // more of everything where the band is bigger
static const uint8_t NT = 6 * SQW_BG_DENSITY;
static const uint8_t NSTAR = 44 * SQW_BG_DENSITY;
static const uint8_t CMTRAIL = 30;
static const uint8_t GRASSW = 80;
struct State {
    float    tx[N] = {}, ty[N] = {}, tscale[N] = {};
    uint16_t tcol[N] = {};
    float    ox[NT] = {}, oy[NT] = {}, oscale[NT] = {};
    bool     oface[NT] = {}, oburnt[NT] = {};
    bool     inited = false;
    float    starX[NSTAR] = {}, starY[NSTAR] = {};
    uint8_t  starMag[NSTAR] = {}, starPh[NSTAR] = {};
    float    ssX = 0, ssY = 0, ssVX = 0, ssVY = 0;
    float    ssAge  = 0.0f;
    uint16_t ssLife = 0;
    uint32_t ssNext = 0;
    float    cmX = 0, cmY = 0, cmVX = 0, cmVY = 0, cmTurn = 0;
    bool     cmLive = false;
    uint32_t cmNext = 0;
    float    cmHx[CMTRAIL] = {}, cmHy[CMTRAIL] = {};
    uint8_t  cmHn = 0;
    float    boX = 0, boY = 0, boS = 1.0f;
    bool     boLive = false;
    uint32_t boNext = 0;
    float    mmX = 0;
    bool     mmLive = false;
    uint32_t mmNext = 0;
    float    lgX = -40.0f;
    bool     lgLive = false;
    uint32_t lgNext = 0;
    uint32_t lgLast = 0;
    uint8_t  grass[GRASSW] = {};
};
}  // namespace bgst_toast

void drawFlyingToasters(TFT_eSPI& t, uint32_t now, int yStart, int yEnd) {
#if defined(CYD)
    // Not built on CYD: five animated backdrops cost ~48 KB and the board has
    // no room in the OTA slot. Settings::backgroundSelectable() keeps this one
    // out of the picker and load() moves anyone saved onto it, so all this body
    // has left to do is keep the call sites compiling.
    drawFireflies(t, now, yStart, yEnd);
#else
    bgst_toast::State& bgS = bgState<bgst_toast::State>(BGS_TOASTERS);
    using bgst_toast::N;
    auto& tx = bgS.tx; auto& ty = bgS.ty; auto& tscale = bgS.tscale;
    auto& tcol = bgS.tcol;
    using bgst_toast::NT;
    auto& ox = bgS.ox; auto& oy = bgS.oy; auto& oscale = bgS.oscale;
    auto& oface = bgS.oface; auto& oburnt = bgS.oburnt;
    auto& inited = bgS.inited;

    // Deep space behind the flock. The original art is just toasters on
    // black; this is a deliberate addition, so it stays quiet -- the
    // toasters are the subject and none of this is allowed to compete
    // with them for attention.
    using bgst_toast::NSTAR;
    auto& starX = bgS.starX; auto& starY = bgS.starY;
    auto& starMag = bgS.starMag; auto& starPh = bgS.starPh;

    // One shooting star and one comet at a time, both usually absent.
    // Rarity is the whole point: something that happens continuously is
    // texture, and texture here would just be visual noise.
    auto& ssX = bgS.ssX; auto& ssY = bgS.ssY; auto& ssVX = bgS.ssVX; auto& ssVY = bgS.ssVY;
    auto& ssAge  = bgS.ssAge;            // frames' worth, in s_animK units
    auto& ssLife = bgS.ssLife;
    auto& ssNext = bgS.ssNext;
    auto& cmX = bgS.cmX; auto& cmY = bgS.cmY; auto& cmVX = bgS.cmVX; auto& cmVY = bgS.cmVY;
    auto& cmTurn = bgS.cmTurn;
    auto& cmLive = bgS.cmLive;
    auto& cmNext = bgS.cmNext;
    // The tail is drawn through where the comet has actually BEEN, not
    // back along its current heading. A heading-derived tail is rigid: it
    // pivots as one piece and reads as a painted-on cone. A position
    // history lags, curves when the flight path curves, and straightens
    // out again behind -- which is the whole difference between a comet
    // and an arrow.
    using bgst_toast::CMTRAIL;
    auto& cmHx = bgS.cmHx; auto& cmHy = bgS.cmHy;
    auto& cmHn = bgS.cmHn;

    // Two After Dark cameos, both rare enough to be a surprise rather than
    // scenery: Boris chasing a slice, and Mowin' Man working the bottom
    // edge. Neither is ever on screen at the same time as the other.
    auto& boX = bgS.boX; auto& boY = bgS.boY; auto& boS = bgS.boS;
    auto& boLive = bgS.boLive;
    auto& boNext = bgS.boNext;
    auto& mmX = bgS.mmX;
    auto& mmLive = bgS.mmLive;
    auto& mmNext = bgS.mmNext;
    // The lil guy walks the mower's line, so the two are interlocked and
    // whichever is already out keeps it until he leaves. His state lives up
    // here rather than in his own block for the same reason: the mower's
    // block runs first and has to be able to see him.
    auto& lgX = bgS.lgX;
    auto& lgLive = bgS.lgLive;
    auto& lgNext = bgS.lgNext;
    auto& lgLast = bgS.lgLast;
    // Grass Mowin' Man cuts. One byte per column: height now, regrowing
    // slowly behind him. A strip rather than a full lawn, because the flock
    // is the subject and a mown lawn across the whole band would take over.
    using bgst_toast::GRASSW;
    auto& grass = bgS.grass;

    int w = t.width();
    int bandH = yEnd - yStart;
    if (bandH < 20) return;

    // The reference art is a flock on plain black. Stars, a shooting star
    // and a comet were added on top of that deliberately -- see the
    // starfield block below, which draws before the flock so everything
    // passes in front of it.
    // (190,190,150) quantises to (182,182,170) -- see drawToasterAt().
    uint16_t chromeCol = (uint16_t)0xBDF2;

    if (!inited) {
        for (uint8_t i = 0; i < N; i++) {
            tx[i]     = (float)random(-w, w);
            ty[i]     = (float)random(yStart, yEnd - 12);
            tcol[i]   = chromeCol;
            tscale[i] = 0.55f + (float)random(0, 100) / 100.0f * 0.45f;
        }
        for (uint8_t i = 0; i < NT; i++) {
            ox[i]     = (float)random(-w, w);
            oy[i]     = (float)random(yStart, yEnd - 14);
            oface[i]  = random(0, 3) == 0;
            oburnt[i] = random(0, 7) == 0;
            oscale[i] = 0.50f + (float)random(0, 100) / 100.0f * 0.40f;
        }
        for (uint8_t i = 0; i < NSTAR; i++) {
            starX[i]   = (float)random(0, w);
            starY[i]   = (float)random(yStart, yEnd);
            // A handful of bright ones carry the field; the rest sit far
            // back. A uniform magnitude reads as a grid of dots.
            starMag[i] = (uint8_t)(random(0, 8) == 0 ? random(200, 256)
                                                     : random(70, 150));
            starPh[i]  = (uint8_t)random(0, 255);
        }
        ssNext = now + (uint32_t)random(2500, 7000);
        cmNext = now + (uint32_t)random(9000, 22000);
        boNext = now + (uint32_t)random(40000, 90000);
        mmNext = now + (uint32_t)random(55000, 120000);
        for (uint8_t i = 0; i < GRASSW; i++) grass[i] = (uint8_t)random(3, 7);
        inited = true;
    }

    t.fillRect(0, yStart, w, bandH, BG);

    // ---- starfield -------------------------------------------------------
    // Drifting down-left while the flock climbs up-right, which reads as
    // parallax for the cost of two adds. Twinkle is a sine on a per-star
    // phase rather than random(), so a star breathes instead of flickering.
    for (uint8_t i = 0; i < NSTAR; i++) {
        starX[i] -= 0.06f * s_animK;
        starY[i] += 0.03f * s_animK;
        if (starX[i] < 0.0f)          starX[i] = (float)w;
        if (starY[i] >= (float)yEnd)  starY[i] = (float)yStart;
        if (starY[i] < (float)yStart) starY[i] = (float)(yEnd - 1);

        const float tw = sinf((float)now / 900.0f + (float)starPh[i] * 0.0246f);
        int b = (int)starMag[i] + (int)(tw * 38.0f);
        if (b < 24)  b = 24;
        if (b > 255) b = 255;
        const uint16_t sc = t.color565((uint8_t)b, (uint8_t)b,
                                       (uint8_t)(b > 235 ? 255 : b + 20));
        t.drawPixel((int)starX[i], (int)starY[i], sc);
        // The brightest few get a one-pixel cross so they read as stars
        // rather than as dust.
        if (starMag[i] > 200) {
            const uint16_t dim = blend(BG, sc, 150);
            t.drawPixel((int)starX[i] - 1, (int)starY[i], dim);
            t.drawPixel((int)starX[i] + 1, (int)starY[i], dim);
            t.drawPixel((int)starX[i], (int)starY[i] - 1, dim);
            t.drawPixel((int)starX[i], (int)starY[i] + 1, dim);
        }
    }

    // ---- shooting star ---------------------------------------------------
    // Fast, short-lived, and gone. Drawn as three segments behind the head,
    // each dimmer than the last, so the streak tapers off instead of
    // ending in a hard stop.
    if (ssLife == 0 && now >= ssNext) {
        ssX    = (float)random(w / 4, w);
        ssY    = (float)random(yStart, yStart + bandH / 3);
        const float sp = 5.0f + (float)random(0, 40) / 10.0f;
        ssVX   = -sp * 0.86f;
        ssVY   =  sp * 0.50f;
        ssAge  = 0.0f;
        ssLife = (uint16_t)random(16, 30);
    }
    if (ssLife > 0) {
        ssX += ssVX * s_animK;
        ssY += ssVY * s_animK;
        // Fade in over the first few frames and out over the last few, so
        // it neither appears nor vanishes as a hard pop.
        const float    remF = (float)ssLife - ssAge;
        const uint16_t rem  = remF > 0.0f ? (uint16_t)remF : 0;
        uint16_t amp = 255;
        if (ssAge < 4.0f) amp = (uint16_t)(64.0f * (ssAge + 1.0f));
        if (rem  < 6)  amp = (uint16_t)(42 * rem);
        for (uint8_t k = 0; k < 3; k++) {
            const float t0 = (float)k * 2.4f, t1 = (float)(k + 1) * 2.4f;
            const uint16_t a = (uint16_t)((amp * (uint16_t)(200 - k * 62)) / 255);
            t.drawLine((int)(ssX - ssVX * t0), (int)(ssY - ssVY * t0),
                       (int)(ssX - ssVX * t1), (int)(ssY - ssVY * t1),
                       blend(BG, WHITE, a));
        }
        t.drawPixel((int)ssX, (int)ssY, blend(BG, WHITE, amp));
        ssAge += s_animK;
        if (ssAge >= (float)ssLife || ssX < -20.0f || ssY > (float)yEnd) {
            ssLife = 0;
            ssNext = now + (uint32_t)random(2500, 7000);
        }
    }

    // ---- comet -----------------------------------------------------------
    // Slower and much rarer than the shooting star, and built the other way
    // round: a solid head with a glow, and a trail that follows the path it
    // actually flew.
    if (!cmLive && now >= cmNext) {
        cmLive = true;
        cmX    = (float)(w + 30);
        cmY    = (float)random(yStart + 4, yEnd - bandH / 3);
        cmVX   = -(1.7f + (float)random(0, 120) / 100.0f);
        cmVY   =  (0.35f + (float)random(0, 55) / 100.0f);
        // A slow constant turn, direction and rate both random, so no two
        // passes trace the same arc.
        cmTurn = (float)random(-16, 17) / 12000.0f;
        cmHn   = 0;
    }
    if (cmLive) {
        // Curve the flight by rotating the velocity a little each frame.
        // Travelling dead straight is most of what made it look static.
        const float cs = cosf(cmTurn * s_animK), sn = sinf(cmTurn * s_animK);
        const float nvx = cmVX * cs - cmVY * sn;
        cmVY = cmVX * sn + cmVY * cs;
        cmVX = nvx;
        cmX += cmVX * s_animK;
        cmY += cmVY * s_animK;

        // Push the new position on, oldest falling off the end.
        for (uint8_t k = CMTRAIL - 1; k > 0; k--) {
            cmHx[k] = cmHx[k - 1];
            cmHy[k] = cmHy[k - 1];
        }
        cmHx[0] = cmX; cmHy[0] = cmY;
        if (cmHn < CMTRAIL) cmHn++;

        const uint16_t ICE = (uint16_t)0xBF1F;
        // Walk the history from the far end forward, so brighter, wider
        // trail nearer the head simply paints over the dimmer tail behind
        // it -- no need to sort or blend anything.
        for (uint8_t k = (uint8_t)(cmHn - 1); k > 0; k--) {
            const float agef = 1.0f - (float)k / (float)CMTRAIL;   // 0 tail .. 1 head
            uint16_t a = (uint16_t)(20.0f + 200.0f * agef * agef);
            const uint16_t col = blend(BG, ICE, a);
            t.drawLine((int)cmHx[k], (int)cmHy[k],
                       (int)cmHx[k - 1], (int)cmHy[k - 1], col);
            // The trail thickens toward the head. Offset across the minor
            // axis so a near-horizontal trail actually gains height.
            if (agef > 0.58f) {
                const float dx = cmHx[k - 1] - cmHx[k], dy = cmHy[k - 1] - cmHy[k];
                const int off = (agef > 0.84f) ? 2 : 1;
                for (int o = 1; o <= off; o++) {
                    if (dx * dx >= dy * dy) {
                        t.drawLine((int)cmHx[k], (int)cmHy[k] - o,
                                   (int)cmHx[k - 1], (int)cmHy[k - 1] - o, col);
                        t.drawLine((int)cmHx[k], (int)cmHy[k] + o,
                                   (int)cmHx[k - 1], (int)cmHy[k - 1] + o, col);
                    } else {
                        t.drawLine((int)cmHx[k] - o, (int)cmHy[k],
                                   (int)cmHx[k - 1] - o, (int)cmHy[k - 1], col);
                        t.drawLine((int)cmHx[k] + o, (int)cmHy[k],
                                   (int)cmHx[k - 1] + o, (int)cmHy[k - 1], col);
                    }
                }
            }
        }

        // Head: a bright core that pulses, so it reads as burning rather
        // than as a drawn dot.
        const float pulse = sinf((float)now / 110.0f);
        t.fillCircle((int)cmX, (int)cmY, 3, WHITE);
        t.drawCircle((int)cmX, (int)cmY, 4, blend(BG, ICE, (uint16_t)(170 + pulse * 60.0f)));
        t.drawCircle((int)cmX, (int)cmY, 6, blend(BG, ICE, (uint16_t)(60 + pulse * 34.0f)));

        if (cmX < -70.0f || cmY > (float)yEnd + 24.0f || cmY < (float)yStart - 24.0f) {
            cmLive = false;
            cmNext = now + (uint32_t)random(9000, 22000);
        }
    }

    // Classic flight path: diagonally up and to the right, off the top
    // corner, re-entering from the lower-left. Every so often a
    // respawning toaster comes back gold-plated instead of chrome — a
    // rare shiny to spot, with a little sparkle trail while it lasts.
    uint16_t goldCol = (uint16_t)0xFEA7;
    for (uint8_t i = 0; i < N; i++) {
        tx[i] += (0.6f + (float)(i % 3) * 0.25f) * tscale[i] * s_animK;
        ty[i] -= (0.15f + (float)(i % 2) * 0.1f) * tscale[i] * s_animK;
        // One tapped three times leaves the flock (see backgroundTap): it
        // is respawned at once, and the pet it became takes over from here.
        if (s_flockTaken == (int8_t)i) { s_flockTaken = -1; tx[i] = (float)w + 50.0f; }
        if (tx[i] > w + 40 || ty[i] < (float)yStart - 44) {
            tx[i]     = (float)(-random(0, 40) - 70);
            ty[i]     = (float)random(yStart + 12, yEnd - 12);
            tcol[i]   = (random(0, 40) == 0) ? goldCol : chromeCol;
            tscale[i] = 0.55f + (float)random(0, 100) / 100.0f * 0.45f;
        }
        // Tell him it is coming. The reverse of the lastFootprint()
        // call this file already makes to find out where he is
        // standing -- he decides for himself whether it is close enough
        // to duck, and rate-limits his own reaction, so firing this for
        // every toaster on every frame costs a couple of compares.
        Potsy::toasterNear((int)tx[i], (int)ty[i]);
        drawToasterAt(t, (int)tx[i], (int)ty[i], now, tcol[i], tscale[i]);
        if (tcol[i] != goldCol && tx[i] >= 0.0f && tx[i] + 44.0f * tscale[i] <= (float)w)
            publishFlockToaster(i, (int)tx[i] + (int)(22.0f * tscale[i]), (int)ty[i] + (int)(15.0f * tscale[i]),
                                (int)(22.0f * tscale[i]), (int)(15.0f * tscale[i]), now);
        if (tcol[i] == goldCol) {
            // Publish the body's centre so a tap can find it. Radius covers
            // the body, not the wings -- the wings sweep and a hit box that
            // tracked them would move under the finger.
            // Only while it is fully on screen: a toaster half off the
            // left edge still had a live hit box over the screen edge.
            if (tx[i] >= 0.0f && tx[i] + 44.0f * tscale[i] <= (float)w) {
                publishGoldToaster((int)tx[i] + (int)(22.0f * tscale[i]),
                                   (int)ty[i] + (int)(15.0f * tscale[i]),
                                   (int)(22.0f * tscale[i]),
                                   (int)(15.0f * tscale[i]), now);
            }
            for (uint8_t k = 1; k <= 3; k++) {
                int spx = (int)(tx[i] - k * 3.5f), spy = (int)(ty[i] + k * 0.9f + 6);
                t.drawPixel(spx, spy, blend(BG, goldCol, (uint16_t)(180 - k * 50)));
            }
        }
    }
    for (uint8_t i = 0; i < NT; i++) {
        ox[i] += (0.7f + (float)(i % 3) * 0.2f) * oscale[i] * s_animK;
        oy[i] -= (0.18f + (float)(i % 2) * 0.12f) * oscale[i] * s_animK;
        if (ox[i] > w + 40 || oy[i] < (float)yStart - 30) {
            ox[i]     = (float)(-random(0, 60) - 16);
            oy[i]     = (float)random(yStart + 14, yEnd - 14);
            oface[i]  = random(0, 3) == 0;
            oburnt[i] = random(0, 7) == 0;
            oscale[i] = 0.50f + (float)random(0, 100) / 100.0f * 0.40f;
        }
        drawToastAt(t, (int)ox[i], (int)oy[i], now, oface[i], oscale[i], oburnt[i]);
    }

    // ---- Boris -----------------------------------------------------------
    if (!boLive && now >= boNext) {
        boLive = true;
        boX    = (float)(-70);
        boY    = (float)random(yStart + 10, yEnd - 46);
        boS    = 0.65f + (float)random(0, 40) / 100.0f;
    }
    if (boLive) {
        boX += 1.1f * s_animK;
        // He rises and falls gently as he drifts, and swipes on a cadence.
        const float bob = sinf((float)now / 620.0f) * 5.0f;
        const bool swipe = ((now / 900u) % 3u) == 0u;
        // The slice he is after, always just out of reach ahead of him.
        const int tx2 = (int)(boX + 52.0f * boS + (swipe ? 5.0f : 0.0f));
        const int ty2 = (int)(boY + bob - 4.0f + sinf((float)now / 300.0f) * 3.0f);
        drawToastAt(t, tx2, ty2, now, false, boS * 0.55f, false);
        drawBorisAt(t, (int)boX, (int)(boY + bob), now, boS, swipe);
        if (boX > (float)(w + 80)) {
            boLive = false;
            boNext = now + (uint32_t)random(40000, 90000);
        }
    }

    // ---- Mowin' Man ------------------------------------------------------
    // The grass only exists while he does. It grows in ahead of his arrival
    // and is gone once he leaves, so the band is plain black the rest of
    // the time -- a permanent lawn under a flock of toasters is a different
    // screensaver.
    if (!mmLive && lgLive && now >= mmNext) {
        // The lil guy has the line. Come back for it shortly rather than
        // give up the slot: he is off it inside fourteen seconds.
        mmNext = now + 5000u;
    } else if (!mmLive && now >= mmNext) {
        mmLive = true;
        mmX    = -50.0f;
        // Starts bare. Seeding the whole strip at once put a full-width
        // green bar across the screen the instant he spawned, which read
        // as a UI element rather than as a lawn.
        for (uint8_t i = 0; i < GRASSW; i++) grass[i] = 0;
    }
    if (mmLive) {
        mmX += 0.85f * s_animK;
        // Stand him on the background floor when the screen has told us
        // where that is. At yEnd he mowed along the very bottom of the
        // band, which is where the detection counters are drawn on top of
        // him -- so he was working underneath the numbers.
        const int gBase = (s_bgFloor > yStart && s_bgFloor <= yEnd)
                          ? s_bgFloor - 1 : yEnd - 1;
        const int colW  = (w + GRASSW - 1) / GRASSW;
        const uint16_t g1 = (uint16_t)0x3CA8;
        const uint16_t g2 = (uint16_t)0x2B66;
        for (uint8_t i = 0; i < GRASSW; i++) {
            const int gx = (int)i * colW;
            if (gx > w) break;
            // A patch that travels with him: grows in ahead, gets cut as the
            // deck passes, holds as stubble just behind, and dies off once
            // he is well past. Nothing exists outside that window, so the
            // band is plain black except right where he is working.
            const float ahead = (float)gx - mmX;
            if (s_animK > 0.0f) {
                if (ahead > 26.0f && ahead < 150.0f) {
                    if (grass[i] < 7 && ((now / 40u + i * 3u) % 5u) == 0u) grass[i]++;
                } else if (ahead <= 26.0f && ahead > -6.0f) {
                    grass[i] = 1;                              // under the deck
                } else if (ahead <= -6.0f && ahead > -110.0f) {
                    if (grass[i] < 3 && ((now / 90u + i) % 29u) == 0u) grass[i]++;
                } else if (grass[i] > 0 && ((now / 60u + i) % 7u) == 0u) {
                    grass[i]--;
                }
            }
            const int gh = (int)grass[i];
            if (gh <= 0) continue;
            t.drawFastVLine(gx, gBase - gh, gh, (i & 1) ? g1 : g2);
        }
        drawMowinManAt(t, (int)mmX, gBase, now, 0.85f);
        if (mmX > (float)(w + 60)) {
            mmLive = false;
            mmNext = now + (uint32_t)random(55000, 120000);
        }
    }

    // ---- the lil guy -----------------------------------------------------
    // Same ground line as the mower, on his own five-minute clock, and
    // deliberately not synchronised with him: they can overlap, and the one
    // time they do is worth more than either of them alone.
    //
    // 1 art pixel per animation frame is the classic walk speed, which at two
    // device pixels an art pixel and 80 ms a frame is 25 px a second -- about
    // fourteen seconds to cross. He is off screen for the other four and
    // three quarter minutes.
    {
        if (!lgNext) lgNext = now + 20000u;          // first one soon after boot
        if (!lgLive && mmLive && now >= lgNext) {
            // Mowin' Man has the line. Same deal in reverse -- wait rather
            // than skip a whole five minute cycle.
            lgNext = now + 5000u;
        } else if (!lgLive && now >= lgNext) {
            lgLive = true;
            lgX = -(float)(LILGUY_W * 2) - 4.0f;
            lgLast = now;
        }
        if (lgLive) {
            if (s_animK > 0.0f) {
                uint32_t ld = now - lgLast;
                if (ld > 200u) ld = 200u;
                lgLast = now;
                lgX += 0.025f * (float)ld;           // 25 px a second
            }
            const int gBase2 = (s_bgFloor > yStart && s_bgFloor <= yEnd)
                               ? s_bgFloor - 1 : yEnd - 1;
            drawLilGuy(t, (int)lgX, gBase2, now, 2);
            publishLilGuy((int)lgX, gBase2, LILGUY_W * 2, LILGUY_H * 2, now);
            if (lgX > (float)(w + 8)) {
                lgLive = false;
                lgNext = now + 300000u;              // once every five minutes
            }
        }
    }
#endif
}

// Ordered dither, so a gradient survives the frame buffer.
//
// The sprite is 8bpp RGB332: 3 bits of red, 3 of green, 2 of blue. Blue
// therefore has FOUR levels for the whole screen, and any smooth blue
// gradient quantises into flat slabs on the panel -- which is invisible
// in a 16-bit preview and extremely visible on the device.
//
// A 4x4 Bayer offset applied before quantisation makes neighbouring
// cells land on opposite sides of the boundary, and the eye integrates
// them back into the gradient. The per-channel step sizes below are the
// quantisation intervals RGB332 actually has (32/32/64), which is why
// blue gets twice the nudge: it is twice as coarse.

// ---- scene slice: AQUARIUM ----------------------------------------------------
static uint16_t ditherRGB(TFT_eSPI& t, float r, float g, float b, uint8_t cell) {
    static const int8_t BAYER[16] = { -8,  0, -6,  2,
                                       4, -4,  6, -2,
                                      -5,  3, -7,  1,
                                       7, -1,  5, -3 };
    const int d = BAYER[cell & 15];
    int rr = (int)r + (d * 32) / 16;
    int gg = (int)g + (d * 32) / 16;
    int bb = (int)b + (d * 64) / 16;
    if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
    if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
    if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
    return t.color565((uint8_t)rr, (uint8_t)gg, (uint8_t)bb);
}

// The same dither for colours already worked out in whole numbers.
static uint16_t ditherRGBi(TFT_eSPI& t, int r, int g, int b, uint8_t cell) {
    static const int8_t BAYER[16] = { -8,  0, -6,  2,
                                       4, -4,  6, -2,
                                      -5,  3, -7,  1,
                                       7, -1,  5, -3 };
    const int d = BAYER[cell & 15];
    int rr = r + d * 2;
    int gg = g + d * 2;
    int bb = b + d * 4;
    if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
    if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
    if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
    return t.color565((uint8_t)rr, (uint8_t)gg, (uint8_t)bb);
}

// sin() in whole numbers: the angle is a sixteen-bit turn (65536 = once
// round), the result is sin x 256. A quarter wave of 65 entries and a
// straight line between them: within half a percent of the real thing.
//
// Here because the aquarium calls sin a thousand times a frame -- per row
// for the light shafts, per column for the waterline, per slice of every
// fish -- and the ESP32-C5 has no floating-point unit. On it, every one of
// those was a few hundred instructions of software arithmetic, and the
// tank drew at eight frames a second (bg 77 ms, 2026-10-02). The Xtensa
// boards have the unit and never noticed; this costs them nothing either.
int isin256(uint16_t a) {   // in theme.h too: the pets use it
    static const uint16_t Q[65] = {
          0,   6,  13,  19,  25,  31,  38,  44,  50,  56,  62,  68,  74,  80,  86,  92,
         98, 104, 109, 115, 121, 126, 132, 137, 142, 147, 152, 157, 162, 167, 172, 177,
        181, 185, 190, 194, 198, 202, 206, 209, 213, 216, 220, 223, 226, 229, 231, 234,
        237, 239, 241, 243, 245, 247, 248, 250, 251, 252, 253, 254, 255, 255, 256, 256, 256 };
    const uint16_t q = a & 0x3FFF;                        // position within the quarter
    const uint16_t i = (a & 0x4000) ? (0x3FFF - q) : q;  // second and fourth quarters run back
    const int lo = Q[i >> 8], hi = Q[(i >> 8) + 1];
    const int v  = lo + (((hi - lo) * (i & 0xFF)) >> 8);
    return (a & 0x8000) ? -v : v;
}
static inline int icos256(uint16_t a) { return isin256((uint16_t)(a + 0x4000)); }
// Radians to a sixteen-bit turn, for the small phases the tank keeps in
// radians. Not for the clock: millis() / 900 in radians overflows this.
static inline uint16_t turn16(float rad) { return (uint16_t)(int32_t)(rad * 10430.378f); }
// The clock's angle instead: sin(now / divisor) wants now x 65536 / (divisor x 2 pi),
// done in 64-bit integers so a board up for weeks wraps cleanly.
static inline uint16_t turnOf(uint32_t now, float divisor) {
    const uint32_t k16 = (uint32_t)(4294967296.0f / (divisor * 6.2831853f));
    return (uint16_t)(((uint64_t)now * k16) >> 16);
}

// Water colour at a given row. The gradient was being open-coded in
// four places with the same magic numbers; a fish that hazes toward a
// slightly different blue than the water it is swimming in stops
// disappearing into the distance, which is the entire point of the
// haze, so they have to agree exactly.
static uint16_t aquaWaterAt(TFT_eSPI& t, int y, int yStart, int bandH) {
    int lit = 256 - ((y - yStart) * 256) / bandH;          // 256 at the surface, 0 on the floor
    if (lit < 0) lit = 0;
    if (lit > 256) lit = 256;
    return t.color565((uint8_t)(4  + ((lit *  7) >> 8)),
                      (uint8_t)(30 + ((lit * 30) >> 8)),
                      (uint8_t)(44 + ((lit * 32) >> 8)));
}

static float fishProfile(uint8_t species, float u);
// fishProfile() sampled at 33 points per species, x 256, so a fish costs
// an array read per slice instead of a powf(). Filled on first use.
static int fishProfile256(uint8_t species, int i, int n) {
    static int16_t FP[3][33];
    static bool    inited = false;
    if (!inited) {
        for (uint8_t sp = 0; sp < 3; sp++)
            for (int k = 0; k <= 32; k++) FP[sp][k] = (int16_t)(fishProfile(sp, (float)k / 32.0f) * 256.0f);
        inited = true;
    }
    if (species > 2) species = 0;
    // u = i / (n - 1), on the 33-point table, straight line between points.
    const int u32 = (n > 1) ? (i * 32 * 256) / (n - 1) : 0;    // u x 32 x 256
    int k = u32 >> 8; if (k > 31) k = 31;
    const int f = u32 & 0xFF;
    return FP[species][k] + (((FP[species][k + 1] - FP[species][k]) * f) >> 8);
}

// Body half-height at u (0 = snout, 1 = tail base), per species. Each
// silhouette has to stay recognisable at eight pixels tall, so these
// are deliberately exaggerated: the angelfish is taller than is
// reasonable, the puffer rounder, the minnow thinner.
static float fishProfile(uint8_t species, float u) {
    switch (species) {
        case 1:   // angelfish -- tall, laterally compressed
            return (u < 0.32f) ? (0.30f + (u / 0.32f) * 0.70f)
                               : (1.0f - powf((u - 0.32f) / 0.68f, 1.5f) * 0.88f);
        case 2:   // puffer -- near-spherical
            return sinf(u * 3.14159f) * 1.00f + 0.06f;
        default:  // minnow -- slim torpedo
            return (u < 0.28f) ? (0.28f + (u / 0.28f) * 0.72f)
                               : (1.0f - powf((u - 0.28f) / 0.72f, 1.35f) * 0.84f);
    }
}

// The same slice-and-flex construction the shark uses, scaled down.
// Head steady, tail sweeping, counter-shaded, with a forked caudal fin.
//
// `detailed` is what ties this to the depth haze: fins and an eye on a
// near fish, bare silhouette on a far one. That is not a shortcut --
// at four pixels tall the extra strokes turn to mush and read as
// noise, and dropping them makes distant fish look distant rather than
// just small.
static void drawFishAt(TFT_eSPI& t, int cx, int cy, int8_t swim, int s,
                       uint8_t species, uint16_t col, uint16_t waterC,
                       uint32_t now, float phase, bool detailed) {
    if (s < 2) s = 2;
    const int8_t fore = swim;
    const int8_t aft  = (int8_t)-swim;
    const float  L    = (species == 2) ? (float)s * 1.9f
                      : (species == 1) ? (float)s * 2.1f
                                       : (float)s * 2.9f;
    const int    NSL  = (int)L + 1;
    const float  ph   = (float)now / 150.0f + phase;

    // Counter-shading derived from the fish's own colour, so each keeps
    // its identity while gaining a lit top and a pale belly.
    const uint16_t back  = col;
    const uint16_t belly = blend(col, (uint16_t)0xFFFF, 110);
    const int snoutX = cx + fore * (int)(L * 0.5f);

    auto waveAt = [&](float u) { return sinf(ph - u * 4.2f) * (0.25f + u * u * (float)s * 0.40f); };
    auto xAt    = [&](float u) { return (float)snoutX + (float)aft * u * L; };
    auto yAt    = [&](float u) { return (float)cy + waveAt(u); };

    // The slices, in whole numbers: a table read for the profile and the
    // integer sine for the flex, where it was a powf() and a sinf() per
    // slice (see isin256). The fins and the eye below are a handful of
    // calls per fish and keep the float forms.
    {
        const uint16_t ph16 = (uint16_t)(turnOf(now, 150.0f) + turn16(phase));
        const uint16_t du16 = (uint16_t)(43808 / (NSL > 1 ? NSL - 1 : 1));  // 4.2 rad per unit of u, per slice
        const int      L256 = (int)(L * 256.0f);
        for (int i = 0; i < NSL; i++) {
            const int hh = (fishProfile256(species, i, NSL) * s) >> 8;
            if (hh < 1) continue;                                     // the float form skipped under half a pixel
            // u x 256, then the flex: sin(ph - 4.2u) x (0.25 + u^2 s 0.40).
            const int u256 = (NSL > 1) ? (i * 256) / (NSL - 1) : 0;
            const int amp256 = 64 + ((u256 * u256 >> 8) * s * 102 >> 8);
            const int wave = (isin256((uint16_t)(ph16 - (uint16_t)(i * du16))) * amp256) >> 16;
            const int x  = snoutX + aft * ((u256 * L256) >> 16);
            const int yc = cy + wave;
            t.drawFastVLine(x, yc - hh, hh, back);
            t.drawFastVLine(x, yc, hh + 1, belly);
        }
    }

    // Forked caudal fin -- two lobes meeting at the peduncle, which is
    // what makes the notch without having to erase anything.
    {
        const int px = (int)xAt(1.0f), py = (int)yAt(1.0f);
        const int tx = px + aft * (int)(s * 1.05f + 1);
        const int lobe = (int)(s * 0.78f) + 1;
        t.fillTriangle(px, py, tx, py - lobe, px + aft * (int)(s * 0.35f), py - 1, back);
        t.fillTriangle(px, py, tx, py + lobe, px + aft * (int)(s * 0.35f), py + 1, back);
    }

    if (!detailed) return;

    // Dorsal fin. The angelfish gets the tall trailing one it is known
    // for; everything else gets a modest triangle.
    {
        const float u  = (species == 1) ? 0.34f : 0.40f;
        const int   px = (int)xAt(u);
        const int   py = (int)yAt(u) - (int)(fishProfile(species, u) * s);
        const int   hgt = (species == 1) ? (int)(s * 1.05f) : (int)(s * 0.55f);
        t.fillTriangle(px + fore * (int)(s * 0.30f), py,
                       px + aft  * (int)(s * 0.20f), py - hgt,
                       px + aft  * (int)(s * 0.45f), py, back);
    }
    // Pectoral fin, swept aft and low.
    {
        const float u  = 0.34f;
        const int   px = (int)xAt(u);
        const int   py = (int)yAt(u) + (int)(fishProfile(species, u) * s * 0.45f);
        t.fillTriangle(px, py,
                       px + aft * (int)(s * 0.55f), py + (int)(s * 0.50f),
                       px + aft * (int)(s * 0.15f), py + 1, belly);
    }
    // Puffer keeps its spines.
    if (species == 2) {
        for (uint8_t k = 0; k < 6; k++) {
            const float a = k * 1.047f + (float)now / 400.0f;
            t.drawPixel(cx + (int)(cosf(a) * (s + 2)), cy + (int)(sinf(a) * (s + 2)), back);
        }
    }
    // Eye. One pale pixel with a dark pupil is enough at this size, and
    // it is the single detail that makes a shape read as alive.
    {
        const float u  = 0.17f;
        const int   px = (int)xAt(u);
        const int   py = (int)yAt(u) - (int)(fishProfile(species, u) * s * 0.34f);
        t.drawPixel(px, py, (uint16_t)0xF79E);
        t.drawPixel(px + fore, py, BLACK);
    }
}

// Half-height of a shark's body at position u along it, 0 at the snout
// and 1 at the base of the tail. Rises fast from a pointed nose, peaks
// just behind the pectorals, then tapers to the narrow peduncle the
// tail hangs off. Three triangles never had this shape; a real shark is
// mostly a taper, and the taper is what the eye recognises.
static float sharkProfile(float u) {
    if (u < 0.30f) return 0.16f + (u / 0.30f) * 0.84f;
    const float k = (u - 0.30f) / 0.70f;
    return 1.0f - k * k * 0.88f;
}

// ---- the Aquarium shark --------------------------------------------------
// TWO touches, not one, and the first one does not catch anything -- it only
// makes him turn round and come back at you.
//
// That is a fix as much as it is a flourish. The shark is deliberately the
// biggest thing in the tank, and between an eight second crossing and a ten
// to twenty-five second nap he is on screen about a THIRD of the time --
// which is the same shape of problem the gold toaster's hit box had, where a
// generous target that is up a lot handed the costume to people who were
// only poking at the background. Splitting it in two means a stray tap costs
// nothing but a turn, and the costume has to be meant twice.
//
// Where he was last drawn, for backgroundTap(). Stale the same way the
// toaster's is: not refreshed in the last few frames means not on screen.
static int      s_sharkX = -1, s_sharkY = 0, s_sharkHW = 0, s_sharkHH = 0;
static uint32_t s_sharkAt = 0;
static bool     s_sharkTurnWanted = false;   // touch one; drawAquarium owns his heading
static bool     s_sharkHunting    = false;   // he has noticed you
static uint32_t s_sharkHuntAt     = 0;       // ...since when
static bool     s_sharkCaught     = false;   // touch two; pending for potsy.cpp
static int      s_sharkFxX = 0, s_sharkFxY = 0;
static uint32_t s_sharkBoltAt = 0;           // ...and the flourish when he goes

static const uint32_t SHARK_HUNT_MS = 14000;

static void publishShark(int cx, int cy, int hw, int hh, uint32_t now) {
    s_sharkX = cx; s_sharkY = cy; s_sharkHW = hw; s_sharkHH = hh; s_sharkAt = now;
}

// A shark drawn as a column of vertical slices rather than a fixed
// outline, which is what lets the body actually flex. Each slice takes
// its centreline from a wave travelling nose-to-tail with amplitude
// growing aft (u*u), so the head barely moves and the tail sweeps --
// which is how a real shark swims, and reads as swimming rather than
// sliding.
//
// Counter-shading does most of the remaining work: dark grey-blue over
// pale belly, split along the flexing centreline. It is the single most
// recognisable thing about a shark seen from the side, and here it
// costs one extra fill per slice.
//
// `swim` is the direction of travel. Every offset below is written in
// terms of `fore` (toward the nose) and `aft` (toward the tail) rather
// than raw signs, because the first version of this got that backwards
// -- the body was laid out *downstream* of the snout, so the animal
// swam tail-first. Naming the two directions makes that class of
// mistake visible at the call site instead of only on screen.
static void drawShark(TFT_eSPI& t, int snoutX, int cy, int8_t swim, int ss, uint32_t now) {
    const int8_t fore = swim;         // toward the nose
    const int8_t aft  = (int8_t)-swim; // toward the tail
    const float  L    = (float)ss * 2.1f;   // snout to tail base
    // One slice per pixel column, not a fixed count: at ss=20 a fixed 26
    // slices sit 1.7px apart and the body renders as a comb of separate
    // vertical lines with gaps between them. Deriving the count from the
    // length keeps it solid at any size.
    const int   NSL   = (int)L + 1;
    const float phase = (float)now / 190.0f;

    const uint16_t back  = (uint16_t)0x3A4B;         // dorsal
    const uint16_t belly = (uint16_t)0xC659;      // ventral
    const uint16_t edge  = (uint16_t)0x2146;

    // Centreline and half-height for any u, shared by the body slices
    // and every fin so the fins stay attached while the body flexes.
    auto waveAt = [&](float u) {
        return sinf(phase - u * 4.6f) * (0.4f + u * u * 6.2f);
    };
    auto yAt = [&](float u) { return (float)cy + waveAt(u); };
    // u = 0 at the snout, 1 at the tail base -- so the body extends AFT
    // of the snout, which is the fix for the backwards swimming.
    auto xAt = [&](float u) { return (float)snoutX + (float)aft * u * L; };

    // ---- body ------------------------------------------------------
    for (int i = 0; i < NSL; i++) {
        const float u  = (float)i / (float)(NSL - 1);
        const float hh = sharkProfile(u) * (float)ss * 0.40f;
        if (hh < 0.5f) continue;
        const int x  = (int)xAt(u);
        const int yc = (int)yAt(u);
        const int h  = (int)hh;
        // Dorsal half dark, ventral half pale, meeting at the flexing
        // centreline rather than a straight one.
        t.drawFastVLine(x, yc - h, h, back);
        t.drawFastVLine(x, yc, h + 1, belly);
        t.drawPixel(x, yc - h, edge);
        t.drawPixel(x, yc + h, edge);
    }

    // ---- caudal fin -------------------------------------------------
    // Heterocercal: upper lobe clearly longer than the lower. Getting
    // this asymmetry right is most of what makes a silhouette read as
    // "shark" instead of "fish".
    {
        const int px = (int)xAt(1.0f), py = (int)yAt(1.0f);
        const int tx = px + aft * (int)(ss * 0.62f);
        t.fillTriangle(px, py, tx, py - (int)(ss * 0.95f), px + aft * (int)(ss * 0.18f), py - 2, back);
        t.fillTriangle(px, py, tx, py + (int)(ss * 0.42f), px + aft * (int)(ss * 0.16f), py + 2, back);
    }

    // ---- dorsal fin -------------------------------------------------
    // Raked aft, the way a shark's is.
    {
        const float u = 0.40f;
        const int px = (int)xAt(u), py = (int)yAt(u) - (int)(sharkProfile(u) * ss * 0.40f);
        t.fillTriangle(px + fore * (int)(ss * 0.16f), py,
                       px + aft  * (int)(ss * 0.10f), py - (int)(ss * 0.62f),
                       px + aft  * (int)(ss * 0.26f), py, back);
    }
    // Second dorsal, small, well aft.
    {
        const float u = 0.80f;
        const int px = (int)xAt(u), py = (int)yAt(u) - (int)(sharkProfile(u) * ss * 0.40f);
        t.fillTriangle(px + fore * 2, py, px + aft * 1, py - (int)(ss * 0.20f), px + aft * 5, py, back);
    }

    // ---- pectoral fin ----------------------------------------------
    // Swept aft and downward, the way a shark holds them level.
    {
        const float u = 0.30f;
        const int px = (int)xAt(u), py = (int)yAt(u) + (int)(sharkProfile(u) * ss * 0.30f);
        t.fillTriangle(px, py,
                       px + aft  * (int)(ss * 0.38f), py + (int)(ss * 0.44f),
                       px + fore * (int)(ss * 0.10f), py + 2, back);
    }

    // ---- head detail ------------------------------------------------
    // Five gill slits, then the eye. Small things, but they are where
    // the eye looks to decide whether a shape is an animal.
    for (uint8_t g = 0; g < 5; g++) {
        const float u  = 0.20f + g * 0.028f;
        const int   px = (int)xAt(u);
        const int   py = (int)yAt(u);
        const int   hh = (int)(sharkProfile(u) * ss * 0.40f);
        t.drawFastVLine(px, py - hh / 2, hh / 2 + 2, edge);
    }
    {
        const float u = 0.13f;
        const int px = (int)xAt(u), py = (int)yAt(u) - (int)(sharkProfile(u) * ss * 0.17f);
        t.fillCircle(px, py, 1, (uint16_t)0xF79E);
        t.drawPixel(px + fore, py, RED);      // the glint, kept
    }
    // Mouth: a short underslung line running aft from the snout.
    {
        const int x0 = (int)xAt(0.05f), y0 = (int)yAt(0.05f) + 1;
        const int x1 = (int)xAt(0.20f), y1 = (int)yAt(0.20f) + (int)(sharkProfile(0.20f) * ss * 0.22f);
        t.drawLine(x0, y0, x1, y1, edge);
    }
}

namespace bgst_aqua {
// species: 0 = minnow, 1 = angelfish, 2 = puffer, 3 = jellyfish
// (its own drift-and-pulse motion instead of side-to-side swimming).
// depth: 0 = right at the glass, 1 = far back. Drives size,
// speed, haze and whether the fish gets drawn with fins at all.
struct Fish { float x, y, speed, phase, depth; int8_t dir; uint8_t size, species; uint16_t col; };
static const uint8_t N = 8;
static const uint8_t NB = 10;
static const uint8_t NRAY = 3;
static const uint8_t NSNOW = 34;
static const uint8_t NS = 26;
struct State {
    Fish     fish[N] = {};
    bool     fInited = false;
    float    bubX[NB] = {}, bubY[NB] = {};
    bool     bInited = false;
    float    sharkX = 0, sharkY = 0;
    int8_t   sharkDir = 1;
    bool     sharkActive = false;
    uint32_t sharkNextAt = 0;
    bool     sharkInited = false;
    bool     sharkFast = false;
    float    rayX[NRAY] = {}, rayW[NRAY] = {}, raySpd[NRAY] = {};
    bool     rayInited = false;
    float    snowX[NSNOW] = {}, snowY[NSNOW] = {}, snowPh[NSNOW] = {};
    bool     snowInited = false;
    float    shX[NS] = {}, shY[NS] = {}, shVX[NS] = {}, shVY[NS] = {};
    bool     shInited = false;
};
}  // namespace bgst_aqua

void drawAquarium(TFT_eSPI& t, uint32_t now, int yStart, int yEnd) {
#if defined(CYD)
    // Not built on CYD: five animated backdrops cost ~48 KB and the board has
    // no room in the OTA slot. Settings::backgroundSelectable() keeps this one
    // out of the picker and load() moves anyone saved onto it, so all this body
    // has left to do is keep the call sites compiling.
    drawFireflies(t, now, yStart, yEnd);
#else
    bgst_aqua::State& bgS = bgState<bgst_aqua::State>(BGS_AQUARIUM);
    // Fish (species, depth): see bgst_aqua above.
    using bgst_aqua::Fish;
    using bgst_aqua::N;
    auto& fish = bgS.fish;
    auto& fInited = bgS.fInited;
    using bgst_aqua::NB;
    auto& bubX = bgS.bubX; auto& bubY = bgS.bubY;
    auto& bInited = bgS.bInited;
    // The rare big shark — mostly parked off-screen, only swims through
    // once in a while. sharkDir is fixed once at spawn (see the spawn
    // block below) -- it used to be recomputed every frame from
    // "which half of the screen is it currently on", which meant it
    // reversed the instant it crossed the midpoint and got stuck
    // oscillating around center forever instead of ever reaching an
    // edge and despawning. Committing to one direction for the whole
    // pass is what actually lets it cross the tank and leave.
    auto& sharkX = bgS.sharkX; auto& sharkY = bgS.sharkY;
    auto& sharkDir = bgS.sharkDir;
    auto& sharkActive = bgS.sharkActive;
    auto& sharkNextAt = bgS.sharkNextAt;
    auto& sharkInited = bgS.sharkInited;
    // Set once he has turned on you: the pass coming back is faster than the
    // one he was making before you touched him.
    auto& sharkFast = bgS.sharkFast;

    int w = t.width();
    int bandH = yEnd - yStart;
    if (bandH < 20) return;

    if (!fInited) {
        // A single cool family rather than five saturated hues from
        // opposite sides of the wheel. CYAN/PINK/YELLOW/GREEN/PURPLE
        // each read as a separate accent competing for attention, which
        // is exactly wrong for something whose job is to sit behind the
        // UI. These stay distinguishable from each other while belonging
        // to the same water -- and muted colours survive RGB332
        // quantisation far better than saturated ones, which clamp to
        // the nearest primary and go garish.
        //
        // Deliberately fixed values rather than Theme constants: the
        // tank's water, sand and light are all fixed too, so pulling the
        // fish from the palette would make them the one element that
        // jumps hue when the theme changes.
        uint16_t cols[5] = { (uint16_t)0x7E38,   // pale aqua
                             (uint16_t)0x5CB6,   // steel blue
                             (uint16_t)0x8E35,   // seafoam
                             (uint16_t)0x4C32,   // dim teal
                             (uint16_t)0xB550 }; // muted sand, one warm note
        for (uint8_t i = 0; i < N; i++) {
            fish[i].x       = (float)random(0, w);
            fish[i].y       = (float)(yStart + random(10, bandH > 20 ? bandH - 10 : bandH));
            fish[i].speed   = 0.3f + (float)random(0, 100) / 100.0f * 0.7f;
            fish[i].phase   = (float)random(0, 6283) / 1000.0f;
            fish[i].dir     = random(0, 2) ? 1 : -1;
            fish[i].species = (uint8_t)((i == 0) ? 3 : random(0, 3));  // guarantee at least one jellyfish
            fish[i].size    = (uint8_t)(4 + random(0, 4));
            fish[i].col     = cols[i % 5];
            fish[i].depth   = (float)random(0, 100) / 100.0f;
        }
        fInited = true;
    }
    if (!bInited) {
        for (uint8_t i = 0; i < NB; i++) {
            bubX[i] = (float)random(0, w);
            bubY[i] = (float)(yStart + random(0, bandH));
        }
        bInited = true;
    }
    if (!sharkInited) { sharkNextAt = now + (uint32_t)random(6000, 16000); sharkInited = true; }

    // ---- water column ----------------------------------------------
    // Two constraints shape everything here, and they pull against each
    // other.
    //
    // First, the frame buffer is 8bpp RGB332: 3 bits of red, 3 of green,
    // 2 of blue. Its levels are evenly spaced over 0..255, so *dark*
    // colours get almost no resolution. The previous, darker water
    // spanned literally two green levels and two blue levels across the
    // whole tank -- which is why it landed on the panel as flat slabs no
    // amount of shading could fix. Lifting the ramp is not a style
    // choice, it is the only way to buy quantisation levels to shade
    // with.
    //
    // Second, UI text sits on top of this, so it cannot go far.
    //
    // The compromise: a brighter surface (spanning four green levels
    // instead of two) plus dithering *vertically only*. A 16-phase
    // ordered offset per row makes consecutive rows straddle the
    // quantisation boundary, and the eye integrates them into a smooth
    // ramp. Dithering horizontally as well was tried and looked worse --
    // at 4px cells it reads as brick-textured noise rather than
    // gradient, because with two levels to work with there is nothing
    // subtle for the pattern to interpolate between.
    using bgst_aqua::NRAY;
    auto& rayX = bgS.rayX; auto& rayW = bgS.rayW; auto& raySpd = bgS.raySpd;
    auto& rayInited = bgS.rayInited;
    if (!rayInited) {
        for (uint8_t i = 0; i < NRAY; i++) {
            rayX[i]   = (float)random(0, w);
            rayW[i]   = 18.0f + (float)random(0, 22);
            raySpd[i] = 0.00012f + (float)random(0, 22) / 100000.0f;
        }
        rayInited = true;
    }
    // Each shaft's sway is one sine per FRAME, here, not one per row: it
    // does not depend on the row. Everything below is whole numbers, most of
    // them x 256 (see isin256 for why).
    int rayC256[NRAY];                                    // centre at the surface, x 256
    for (uint8_t i = 0; i < NRAY; i++)
        rayC256[i] = (int)((rayX[i] + sinf((float)now * raySpd[i] + (float)i * 1.7f) * 16.0f) * 256.0f);
    // How far into a shaft each nested span is lit: fade x (1 - frac)^2 x 3
    // for frac = 1, 0.75, 0.5, 0.25, x 256. The outermost is zero and skipped.
    static const int KK256[4] = { 0, 48, 192, 432 };
    // The vignette's five darkenings, (1 - v) x 256 for v = 0.05 + 0.065 k.
    static const int VIG256[5] = { 243, 227, 210, 193, 177 };
    for (int y = DrawBand::top(yStart); y < DrawBand::bot(yEnd); y++) {
        const int dd   = y - yStart;
        const int d256 = (dd * 256) / bandH;                 // 0 surface, 256 floor
        const int lit  = 256 - d256;
        // A narrow ramp, deliberately. Widening it to buy quantisation
        // levels backfired: a broad range crosses several RGB332
        // boundaries, and each crossing is a visible plateau -- at one
        // point the mid-depth water landed on a green level with blue
        // quantised to zero and turned into a slab of dark green.
        //
        // Spanning roughly a single step instead means there is only one
        // boundary in the whole tank, and the dither hides that one. The
        // result is nearly flat, which is the correct answer for
        // something whose job is to sit behind the UI: this is a
        // background, not a showpiece gradient.
        const int baseR =  4 * 256 + lit *  7;              // x 256
        const int baseG = 30 * 256 + lit * 30;
        const int baseB = 44 * 256 + lit * 32;
        // One phase per row: the gradient is vertical, so this is where
        // the dither has to act.
        const uint8_t cell = (uint8_t)(y & 15);
        t.drawFastHLine(0, y, w, ditherRGBi(t, baseR >> 8, baseG >> 8, baseB >> 8, cell));

        // Shafts, as a few nested spans per ray rather than one flat
        // band -- a single span gave each shaft a hard edge that the
        // quantisation then made into a visible rectangle.
        if (d256 < 154) {                                    // the top 60% of the tank
            const int fade256 = ((154 - d256) * 256 / 154) * 51 >> 8;   // (1 - d/0.6) x 0.20, x 256
            for (uint8_t i = 0; i < NRAY; i++) {
                const int rc = (rayC256[i] + dd * 77) >> 8;             // leans 0.30 px per row
                const int rh256 = (int)(rayW[i] * 256.0f) + dd * 41;    // widens 0.16 px per row
                for (uint8_t k = 1; k < 4; k++) {
                    const int kk256 = (fade256 * KK256[k]) >> 8;
                    if (kk256 < 5) continue;                             // under 0.02: too faint to draw
                    const int hw = (rh256 * (4 - k)) >> 10;             // rh x frac, frac = 1 - k/4
                    int xs = rc - hw, xe = rc + hw;
                    if (xs < 0) xs = 0;
                    if (xe > w) xe = w;
                    if (xe <= xs) continue;
                    t.drawFastHLine(xs, y, xe - xs,
                                    ditherRGBi(t, (baseR + (((180 * 256 - baseR) * kk256) >> 8)) >> 8,
                                                  (baseG + (((240 * 256 - baseG) * kk256) >> 8)) >> 8,
                                                  (baseB + (((255 * 256 - baseB) * kk256) >> 8)) >> 8, cell));
                }
            }
        }

        // Vignette, as a smooth-ish falloff in five steps rather than
        // the three hard bands this used to draw.
        for (uint8_t k = 0; k < 5; k++) {
            const int   ww = (w * (6 - k)) / 40;
            if (ww < 1) continue;
            const uint16_t vc = ditherRGBi(t, (baseR * VIG256[k]) >> 16,
                                              (baseG * VIG256[k]) >> 16,
                                              (baseB * VIG256[k]) >> 16, cell);
            t.drawFastHLine(0, y, ww, vc);
            t.drawFastHLine(w - ww, y, ww, vc);
        }
    }

    // Shared by the waterline and the marine snow below -- both are
    // lit by the same surface light the shafts come from.
    // Tinted toward the water rather than near-white. A white shaft on
    // dark teal is the highest-contrast thing on the screen, which made
    // the lighting read as an effect laid over the scene instead of
    // light inside it.
    const uint16_t rayCol = (uint16_t)0x75F9;

    // Waterline. The surface itself rises and falls across the tank
    // rather than being ruled flat: two travelling waves at different
    // rates, so the crest never repeats on a fixed pitch. A dead-level
    // top edge is what was reading as "a rectangle of blue" instead of
    // the underside of water.
    // Four sines per column became four table reads: the phases that move
    // with time are worked out once here, as sixteen-bit turns, and the per
    // column parts are a multiply each.
    {
        const uint16_t t900  = turnOf(now, 900.0f);
        const uint16_t t1500 = turnOf(now, 1500.0f);
        const uint16_t t260  = turnOf(now, 260.0f);
        const uint16_t t350  = turnOf(now, 350.0f);
        const uint16_t waterDark = (uint16_t)0x0A2D;
        for (int x = 0; x < w; x += 2) {
            // 0.055 and 0.019 rad per pixel are 574 and 198 turn-units.
            const int surf = (isin256((uint16_t)(x * 574 + t900)) * 410           // x 1.6
                            + isin256((uint16_t)(x * 198 - t1500)) * 282) >> 16;  // x 1.1
            const int wy = yStart + 2 + surf;
            for (uint8_t k = 0; k < 2; k++) {
                const int yy = wy + k;
                if (yy < yStart || yy >= yEnd) continue;
                // 26 + 46 (0.5 + 0.5 sin): 49 + 23 sin.
                const int sv = isin256((uint16_t)(x * 939 + (k ? t350 : t260)));  // 0.09 rad per pixel
                const uint8_t a = (uint8_t)(49 + ((23 * sv) >> 8));
                t.drawFastHLine(x, yy, 2, blend(waterDark, rayCol, a));
            }
        }
    }

    // ---- marine snow ------------------------------------------------
    // Suspended particulate drifting down. Almost invisible individually
    // and the single strongest "this is a volume of water, not empty
    // space" cue there is.
    using bgst_aqua::NSNOW;
    auto& snowX = bgS.snowX; auto& snowY = bgS.snowY; auto& snowPh = bgS.snowPh;
    auto& snowInited = bgS.snowInited;
    if (!snowInited) {
        for (uint8_t i = 0; i < NSNOW; i++) {
            snowX[i]  = (float)random(0, w);
            snowY[i]  = (float)(yStart + random(0, bandH));
            snowPh[i] = (float)random(0, 6283) / 1000.0f;
        }
        snowInited = true;
    }
    const uint16_t snowT = turnOf(now, 1400.0f);
    for (uint8_t i = 0; i < NSNOW; i++) {
        snowY[i] += (0.10f + (float)(i % 3) * 0.05f) * s_animK;
        if (snowY[i] > (float)yEnd) {
            snowY[i] = (float)yStart;
            snowX[i] = (float)random(0, w);
        }
        const int px = (int)snowX[i] + ((isin256((uint16_t)(snowT + turn16(snowPh[i]))) * 5) >> 8);
        const int py = (int)snowY[i];
        if (px < 0 || px >= w) continue;
        const uint16_t waterC = aquaWaterAt(t, py, yStart, bandH);
        t.drawPixel(px, py, blend(waterC, rayCol, (uint8_t)(90 + (i % 5) * 26)));
    }


    // ---- seabed with caustics ---------------------------------------
    // The dancing light net on the floor is the most recognisable
    // underwater cue there is, and it is the cheapest thing here: the
    // pattern is a 64x64 tile baked into flash (see caustic_tile.h), so
    // per pixel this is one array read, not five sinf calls.
    //
    // Projection is what makes it read as a floor rather than wallpaper.
    // Sampling at u = x*z and v = z, with z growing toward the back of
    // the tank, compresses the pattern with distance exactly the way
    // perspective does -- cells are broad and open at the front and
    // squeeze toward the back wall. The two scroll offsets drift at
    // different rates so the net crawls and shifts instead of sliding
    // rigidly.
    const int floorTop = yEnd - bandH / 4;
    if (floorTop > yStart + 4) {
        const float su = (float)now / 320.0f;
        const float sv = (float)now / 260.0f;
        // Caustics brighten and dim together as the surface above moves.
        const float breathe = 0.72f + 0.28f * sinf((float)now / 1700.0f);
        const uint16_t causticCol = (uint16_t)0x8E59;
        const int suI = (int)su;
        for (int y = DrawBand::top(floorTop); y < DrawBand::bot(yEnd); y++) {
            const float near = (float)(y - floorTop) / (float)(yEnd - floorTop); // 0 back, 1 front
            const float z    = 1.0f / (0.20f + near * 0.80f);
            // Sand, seen through progressively more water toward the
            // back -- so the floor fades into the haze rather than
            // meeting the back wall at a hard line.
            const uint16_t waterC = aquaWaterAt(t, y, yStart, bandH);
            // Grey-green rather than warm tan. Sand against teal water
            // was the single biggest hue clash in the tank -- two
            // opposed temperatures meeting at a hard line across the
            // bottom of the screen.
            const uint16_t sand = blend(waterC, (uint16_t)0x6BAD,
                                        (uint8_t)(22 + near * 88));
            t.drawFastHLine(0, y, w, sand);

            const int v = (int)(z * 14.0f + sv) & (CAUSTIC_N - 1);
            // The per-pixel work in whole numbers: the row's perspective
            // scale x 256 for the tile lookup, and the row's brightness x 256
            // for the light. A float row, an integer pixel.
            const int zq  = (int)(z * 0.42f * 256.0f);
            const int lit = (int)(breathe * (0.45f + near * 0.55f) * 0.26f * 256.0f);
            for (int x = 0; x < w; x += 2) {
                const int u = ((((x - w / 2) * zq) >> 8) + suI) & (CAUSTIC_N - 1);
                const uint8_t c = CAUSTIC_TILE[v * CAUSTIC_N + u];
                if (c < 30) continue;
                // Light reaching the floor falls off toward the back.
                const int a = (c * lit) >> 8;
                if (a < 8) continue;
                t.drawFastHLine(x, y, 2, blend(sand, causticCol, (uint8_t)a));
            }
        }
        // Where the floor meets the water, a soft lip rather than a cut.
        t.drawFastHLine(0, floorTop, w, blend((uint16_t)0x0947,
                                              (uint16_t)0x4AEB, 55));
    }

    // Kelp: jointed multi-segment strands, sway amplitude growing
    // toward the tip like real kelp anchored at the base, with little
    // leaf ticks along each segment.
    int weedBaseY = yEnd - 1;
    static const uint8_t NW = 6;
    for (uint8_t i = 0; i < NW; i++) {
        int baseX = 5 + (int)(i * (w - 10) / (float)(NW - 1));
        int segs = 5 + (i % 3);
        int segH = (bandH / 3) / segs; if (segH < 2) segH = 2;
        // Muted into the same family as everything else. Full-strength
        // GREEN was reading as a separate foreground object rather than
        // planting in the same water.
        uint16_t weedCol = (i % 2 == 0) ? (uint16_t)0x4C0D
                                        : (uint16_t)0x5C70;
        float ampGrow = 0.0f;
        int px = baseX, py = weedBaseY;
        for (int s = 0; s < segs; s++) {
            ampGrow += 0.9f;
            float sway = sinf((float)now / 850.0f + i * 1.7f + s * 0.5f) * ampGrow;
            int nx = baseX + (int)sway;
            int ny = py - segH;
            t.drawLine(px, py, nx, ny, weedCol);
            if (s % 2 == 0) t.drawLine(px, py - segH / 2, px + ((nx > px) ? 3 : -3), py - segH / 2 - 1, weedCol);
            px = nx; py = ny;
        }
    }

    for (uint8_t i = 0; i < NB; i++) {
        bubY[i] -= 0.6f * s_animK;
        if (bubY[i] < yStart) { bubY[i] = (float)yEnd; bubX[i] = (float)random(0, w); }
        t.drawCircle((int)bubX[i], (int)bubY[i], 1, VAPOR_BLUE);
    }

    // Fish panic and speed up while the shark is out — a little
    // reactive touch that ties the tank together.
    float fleeMul = sharkActive ? 2.2f : 1.0f;

    for (uint8_t i = 0; i < N; i++) {
        Fish& f = fish[i];

        if (f.species == 3) {
            // Jellyfish: slow vertical bob + pulsing bell + trailing
            // tentacles, independent of the side-to-side swimmers.
            f.y += sinf((float)now / 1400.0f + f.phase) * 0.15f * s_animK;
            f.x += sinf((float)now / 2600.0f + f.phase) * 0.06f * s_animK;
            if (f.x < 0) f.x = 0;
            if (f.x > w) f.x = (float)w;
            if (f.y < yStart + 8) f.y = (float)(yStart + 8);
            if (f.y > yEnd - 8)   f.y = (float)(yEnd - 8);
            int jx = (int)f.x, jy = (int)f.y;
            int s = (int)(f.size * (1.0f - f.depth * 0.42f));
            if (s < 2) s = 2;
            const uint16_t jw = aquaWaterAt(t, jy, yStart, bandH);
            const uint16_t jc = blend(jw, f.col, (uint8_t)(200 - f.depth * 130));
            float pulse = 0.7f + 0.3f * sinf((float)now / 500.0f + f.phase);
            t.fillEllipse(jx, jy, s, (int)(s * 0.6f * pulse), jc);
            for (uint8_t k = 0; k < 4; k++) {
                int tx = jx - s + k * (2 * s) / 3;
                int ty = jy + (int)(s * 0.6f);
                int wob = (int)(sinf((float)now / 260.0f + k + f.phase) * 3.0f);
                t.drawLine(tx, ty, tx + wob, ty + s, blend(jw, f.col, (uint8_t)(130 - f.depth * 90)));
            }
            continue;
        }

        // Distant fish swim slower as well as smaller and hazier -- an
        // object further away subtends less angular motion, and matching
        // all three is what stops a far fish reading as a small near one.
        const float near = 1.0f - f.depth;
        f.x += f.dir * f.speed * fleeMul * (0.55f + near * 0.45f) * s_animK;
        if (f.dir > 0 && f.x > w + 12) f.x = -12;
        if (f.dir < 0 && f.x < -12)    f.x = (float)(w + 12);
        // Occasionally turn around mid-tank instead of only at the
        // edges — keeps the motion from feeling like a fixed loop.
        if (s_animK > 0.0f && !sharkActive && random(0, 900) == 0) f.dir = (int8_t)-f.dir;
        float bob = sinf((float)now / 700.0f + f.phase) * 2.0f;

        const int fx = (int)f.x;
        const int fy = (int)(f.y + bob);
        int s = (int)(f.size * (0.55f + near * 0.45f));
        if (s < 2) s = 2;

        // Depth haze: water eats contrast and colour with distance --
        // red first -- so a far fish should be a dim blue-grey shape
        // rather than a crisp coloured one. Blending toward the water at
        // its own row is what makes the tank read as a volume with
        // things at different distances in it, instead of sprites on a
        // gradient. It is also the cue that lets the detail drop below
        // pass unnoticed.
        const uint16_t waterC = aquaWaterAt(t, fy, yStart, bandH);
        // Never fully un-hazed: at 255 a near fish is drawn in pure
        // body colour and pops off the background like a sticker. 225
        // leaves it clearly the sharpest thing in the tank while still
        // sharing the water's cast.
        const uint16_t hazed  = blend(waterC, f.col, (uint8_t)(225.0f - f.depth * 160.0f));
        drawFishAt(t, fx, fy, f.dir, s, f.species, hazed, waterC,
                   now, f.phase, f.depth < 0.55f);
    }


    // ---- the shoal --------------------------------------------------
    // Actual flocking, not a scripted formation: each small fish steers
    // by the three classic boids rules against whichever neighbours are
    // within range -- push apart when too close, match the local
    // heading, drift toward the local centre. Nothing tells the school
    // where to go; the shape it makes is emergent, which is why it
    // bends around itself and re-forms after being broken.
    //
    // It is also nearly free. Twenty-six fish is 650 neighbour tests a
    // frame, a few floating-point operations each, against a frame that
    // spends 22ms of its 29 waiting on SPI.
    //
    // The shark is what makes it worth having: the flee term below
    // scales as 1/d^2, so a pass through the middle blows the school
    // apart and the cohesion rule pulls it back together afterwards
    // without anyone scripting the recovery.
    using bgst_aqua::NS;
    auto& shX = bgS.shX; auto& shY = bgS.shY; auto& shVX = bgS.shVX; auto& shVY = bgS.shVY;
    auto& shInited = bgS.shInited;
    if (!shInited) {
        for (uint8_t i = 0; i < NS; i++) {
            shX[i]  = (float)random(0, w);
            shY[i]  = (float)(yStart + random(6, bandH > 12 ? bandH - 12 : bandH));
            shVX[i] = ((float)random(0, 200) - 100.0f) / 120.0f;
            shVY[i] = ((float)random(0, 200) - 100.0f) / 320.0f;
        }
        shInited = true;
    }
    {
        const float R2   = 28.0f * 28.0f;   // neighbourhood
        const float SEP2 =  7.0f *  7.0f;   // personal space
        const int   shFloor = floorTop - 5;
        for (uint8_t i = 0; i < NS; i++) {
            float ccx = 0, ccy = 0, avx = 0, avy = 0, spx = 0, spy = 0;
            uint8_t n = 0;
            for (uint8_t j = 0; j < NS; j++) {
                if (j == i) continue;
                const float dx = shX[j] - shX[i], dy = shY[j] - shY[i];
                const float d2 = dx * dx + dy * dy;
                if (d2 > R2) continue;
                n++;
                ccx += shX[j];  ccy += shY[j];
                avx += shVX[j]; avy += shVY[j];
                if (d2 < SEP2 && d2 > 0.5f) { spx -= dx / d2; spy -= dy / d2; }
            }
            if (s_animK > 0.0f) {
            if (n) {
                ccx /= n; ccy /= n; avx /= n; avy /= n;
                shVX[i] += (ccx - shX[i]) * 0.0015f + (avx - shVX[i]) * 0.055f + spx * 1.6f;
                shVY[i] += (ccy - shY[i]) * 0.0015f + (avy - shVY[i]) * 0.055f + spy * 1.6f;
            }
            // Stay in the tank.
            if (shX[i] < 10.0f)            shVX[i] += 0.06f;
            if (shX[i] > (float)(w - 10))  shVX[i] -= 0.06f;
            if (shY[i] < (float)(yStart + 8)) shVY[i] += 0.06f;
            if (shY[i] > (float)shFloor)      shVY[i] -= 0.06f;

            if (sharkActive) {
                const float dx = shX[i] - sharkX, dy = shY[i] - sharkY;
                const float d2 = dx * dx + dy * dy;
                if (d2 < 4200.0f && d2 > 1.0f) {
                    shVX[i] += dx / d2 * 34.0f;
                    shVY[i] += dy / d2 * 34.0f;
                }
            }

            float sp = sqrtf(shVX[i] * shVX[i] + shVY[i] * shVY[i]);
            const float cap = sharkActive ? 2.8f : 1.25f;
            if (sp > cap)                 { shVX[i] *= cap / sp;  shVY[i] *= cap / sp; }
            else if (sp < 0.30f && sp > 0.001f) { shVX[i] *= 0.30f / sp; shVY[i] *= 0.30f / sp; }
            }
            shX[i] += shVX[i] * s_animK;
            shY[i] += shVY[i] * s_animK;
        }
        // Drawn small and tinted toward the water they are sitting in,
        // so the school reads as a cloud at middle distance rather than
        // 26 individually legible fish in the foreground.
        //
        // Shape matters more than detail at this size. These used to be
        // a solid triangle with a dot behind it, which reads as an
        // arrowhead -- a dart, not an animal. Two cues fix that, and
        // neither is "more pixels":
        //
        //   - a FORKED tail. The notch is the single strongest "fish"
        //     signal there is, and it costs nothing: two small triangles
        //     sharing the peduncle leave the notch between them rather
        //     than needing anything erased.
        //   - a TAPERED body. An ellipse has a round front and narrows
        //     to a waist, where a triangle is widest at the back and
        //     points the wrong way entirely.
        //
        // The tail also wags, out of phase per fish, so a school in
        // formation still looks like many animals rather than one
        // rigid flock of copies.
        for (uint8_t i = 0; i < NS; i++) {
            const int fx = (int)shX[i], fy = (int)shY[i];
            if (fx < -6 || fx > w + 6 || fy < yStart || fy >= yEnd) continue;
            const uint16_t waterC = aquaWaterAt(t, fy, yStart, bandH);
            const uint16_t c    = blend(waterC, (uint16_t)0xCF5A, 205);
            const uint16_t cDim = blend(waterC, (uint16_t)0xCF5A, 140);
            const int8_t fore = (shVX[i] >= 0.0f) ? 1 : -1;
            const int8_t aft  = (int8_t)-fore;

            // Body: widest just behind the head, tapering aft.
            t.fillEllipse(fx, fy, 3, 2, c);
            t.drawPixel(fx + fore * 3, fy, c);              // snout

            // Forked tail, wagging on its own phase.
            const int wag = (int)(sinf((float)now / 130.0f + (float)i * 0.9f) * 1.6f);
            const int px = fx + aft * 2;                    // peduncle
            const int tx = fx + aft * 5;
            t.fillTriangle(px, fy, tx, fy - 2 + wag, px + aft, fy - 1, c);
            t.fillTriangle(px, fy, tx, fy + 2 + wag, px + aft, fy + 1, c);

            // One dark pixel for an eye. At six pixels long it is the
            // difference between a shape and a creature.
            t.drawPixel(fx + fore * 2, fy - 1, cDim);
        }
    }

    // The shark: dormant most of the time, then commits to one straight
    // crossing of the tank before disappearing again — a little payoff
    // for watching the tank, now that it actually reaches the far edge
    // instead of getting stuck oscillating around center (see sharkDir's
    // comment above).
    if (!sharkActive && now >= sharkNextAt) {
        sharkActive = true;
        sharkFast   = false;
        s_sharkHunting = false;             // a fresh crossing, a fresh chance
        bool fromLeft = random(0, 2) == 0;
        sharkX   = fromLeft ? -40.0f : (float)(w + 40);
        sharkDir = fromLeft ? 1 : -1;
        sharkY   = (float)(yStart + random(8, bandH > 16 ? bandH - 8 : bandH));
    }
    if (sharkActive) {
        // Touch one landed on him: turn, and come back harder. The heading
        // lives in here, so the tap only leaves a note.
        if (s_sharkTurnWanted) {
            s_sharkTurnWanted = false;
            sharkDir  = (int8_t)-sharkDir;
            sharkFast = true;
        }
        // Taken: he bolts for the nearest edge rather than finishing the pass.
        const bool bolting = s_sharkBoltAt && (now - s_sharkBoltAt) < 1200u;
        const float speed = bolting ? 7.0f : (sharkFast ? 3.4f : 1.8f);
        sharkX += sharkDir * speed * s_animK;
        int8_t dir = sharkDir;
        // Nearly double the old size (12 -> 20) -- unmistakably the
        // biggest thing in the tank instead of just another fish shape.
        int ss = 20;
        // A slow vertical prowl instead of a dead-flat line, so it
        // reads as hunting rather than sliding on a rail.
        float prowl = sinf((float)now / 900.0f) * 4.0f;
        int sx = (int)sharkX, sy = (int)(sharkY + prowl);
        // Cast a shadow on the seabed before drawing the animal, so it
        // sits under everything. Nothing else in the tank connects the
        // swimmers to the floor, and this one ellipse is what stops the
        // shark reading as a sticker on the glass -- it tracks him
        // horizontally, and softens and spreads the further above the
        // floor he is, the way a real shadow does.
        if (floorTop < yEnd - 2) {
            const float above = (float)(floorTop - sy) / (float)bandH;   // 0 = on the floor
            const float tight = 1.0f - (above > 0.0f ? (above < 1.0f ? above : 1.0f) : 0.0f);
            const int   shW   = (int)(ss * (1.5f + (1.0f - tight) * 1.1f));
            const int   shH   = 2 + (int)(ss * 0.16f * (1.0f - tight));
            const uint8_t a   = (uint8_t)(28 + tight * 62);
            t.fillEllipse(sx, floorTop + shH + 1, shW, shH,
                          blend((uint16_t)0x4206, (uint16_t)0x0042, a));
        }
        // Snout LEADS the centre point: the body is laid out aft of
        // whatever x is passed here, so passing sx - dir*ss put the nose
        // behind the tail and the animal swam backwards.
        drawShark(t, sx + dir * ss, sy, dir, ss, now);
        // His body box, for the tap. Not a generous circle: see the note on
        // s_sharkX above, and the gold toaster's before it.
        publishShark(sx, sy, ss, (int)(ss * 0.45f), now);
        // The flourish. It plays whether or not the costume was already
        // yours -- catching him is the fun part, and a second catch that
        // silently did nothing would teach you to stop trying.
        if (bolting) {
            const uint32_t age = now - s_sharkBoltAt;
            const int      r   = (int)(age * 0.09f);
            if (r < ss * 4) {
                const uint16_t ring = blend(BG, WHITE, (uint16_t)(220 - (age >> 2)));
                t.drawCircle(s_sharkFxX, s_sharkFxY, r, ring);
                t.drawCircle(s_sharkFxX, s_sharkFxY, r / 2, ring);
            }
        }

        // A close pass "gulps" any regular fish caught right at the
        // mouth -- not a real removal, just an instant respawn off the
        // far edge headed the other way, so it reads as startling off
        // after a near miss rather than anything grim. Jellyfish drift
        // independently of the swimmers and sit this out.
        int mouthX = sx + dir * ss, mouthY = sy;
        for (uint8_t i = 0; i < N; i++) {
            Fish& f = fish[i];
            if (f.species == 3) continue;
            float ddx = f.x - (float)mouthX, ddy = f.y - (float)mouthY;
            if (ddx * ddx + ddy * ddy < 100.0f) {
                f.x   = (dir > 0) ? (float)(w + 10) : -10.0f;
                f.y   = (float)(yStart + random(10, bandH > 20 ? bandH - 10 : bandH));
                f.dir = (int8_t)-dir;
            }
        }

        if (sx < -(ss * 3) || sx > w + ss * 3) {
            if (s_sharkHunting && (now - s_sharkHuntAt) < SHARK_HUNT_MS) {
                // Not done with you. Turn at the edge and come back.
                sharkDir = (int8_t)-sharkDir;
            } else {
                sharkActive    = false;
                sharkFast      = false;
                s_sharkHunting = false;
                s_sharkX       = -1;        // gone: no stale box to tap
                sharkNextAt    = now + (uint32_t)random(10000, 25000);
            }
        }
    }
#endif
}

// ---- XYZZY ----------------------------------------------------------------
// The magic word from the first adventure game. Every so often the terminal
// types it, large, either side of Potsy, and holds it for a few seconds.
// Tap it three times (three appearances) and consumeXyzzy() reports each
// one; the third is the YZZERD unlock.
//
// Either side of him, not centred like the banner below: he stands in the
// middle of this band and a centred word is behind him.
static const uint32_t XYZZY_SHOW_MS = 3500;
static const uint8_t  XYZZY_NEEDED  = 3;
static uint32_t s_xyzzyNextAt = 0, s_xyzzyStart = 0, s_xyzzyHitAt = 0;
// Where the word is RIGHT NOW, so a tap can find it -- same shape as the
// lodge and the eye: published every frame it is up, stale after 250 ms.
static int      s_xyzzyX[2] = { 0, 0 }, s_xyzzyY = 0, s_xyzzyHW = 0, s_xyzzyHH = 0;
static uint32_t s_xyzzyAt = 0;
static uint8_t  s_xyzzyTaps = 0, s_xyzzyPending = 0;

// ---- scene slice: TERMINAL LOG ------------------------------------------------

uint8_t consumeXyzzy() {
    const uint8_t n = s_xyzzyPending;
    s_xyzzyPending = 0;
    return n;
}

// Bring the word up now rather than on its own clock: the console's XYZZY
// command and the emulator, so the unlock can be tested without waiting.
void summonXyzzy() { if (!s_xyzzyStart) s_xyzzyNextAt = 1; }

static void drawXyzzy(TFT_eSPI& t, uint32_t now, int yStart, int bandH) {
    if (!s_xyzzyNextAt) s_xyzzyNextAt = now + (uint32_t)random(12000, 24000);
    if (!s_xyzzyStart) {
        if (now < s_xyzzyNextAt) return;
        s_xyzzyStart = now ? now : 1;
        s_xyzzyHitAt = 0;
    }
    const bool hit = s_xyzzyHitAt != 0;
    if (hit ? (now - s_xyzzyHitAt > 450) : (now - s_xyzzyStart > XYZZY_SHOW_MS)) {
        s_xyzzyStart  = 0;
        s_xyzzyHitAt  = 0;
        s_xyzzyNextAt = now + (uint32_t)random(14000, 28000);
        return;
    }
    const int w  = t.width();
    const int sz = (w >= 300) ? 2 : 1;
    const int cw = 6 * sz * 5, ch = 8 * sz;              // "XYZZY"
    const int cy = yStart + bandH / 3;
    // Tapped: it flashes inverted, then goes. Otherwise yellow on the dark,
    // with a cursor blinking after it, so it reads as typed.
    const uint16_t ink = hit ? BG : VAPOR_YELLOW, paper = hit ? VAPOR_YELLOW : BG;
    t.setTextSize(sz);
    t.setTextColor(ink, paper);
    for (uint8_t k = 0; k < 2; k++) {
        const int cx = k == 0 ? w / 5 : w - w / 5;
        t.fillRect(cx - cw / 2 - 4, cy - ch / 2 - 3, cw + 8 + 6 * sz, ch + 6, paper);
        t.drawRect(cx - cw / 2 - 4, cy - ch / 2 - 3, cw + 8 + 6 * sz, ch + 6, VAPOR_YELLOW);
        t.setCursor(cx - cw / 2, cy - ch / 2);
        t.print("XYZZY");
        if (!hit && ((now / 300) & 1)) t.fillRect(cx + cw / 2 + sz, cy - ch / 2, 5 * sz, ch, VAPOR_YELLOW);
        s_xyzzyX[k] = cx + 3 * sz;
    }
    t.setTextSize(1);
    if (!hit) {
        // Generous: it is a word to be poked at, not a target to be hit.
        s_xyzzyY = cy; s_xyzzyHW = cw / 2 + 4 + 3 * sz + 8; s_xyzzyHH = ch / 2 + 3 + 10;
        s_xyzzyAt = now ? now : 1;
    }
}

// Two independently-scrolling columns (different add intervals so they
// never sync up) side by side, so the log fills the full screen width
// instead of a narrow strip down the left.
// Lines kept per column, and columns across. Two columns of twenty lines fill
// a 320 or 480 band; the Tab5's 640x360 had a third of its width and half its
// height empty, so a band 600 or wider gets three columns of up to forty.
static const uint8_t TERM_LINES = (SQW_BG_MAX_W >= 600) ? 40 : 20;
static const uint8_t TERM_COLS  = (SQW_BG_MAX_W >= 600) ? 3 : 2;
struct TermCol { char lines[TERM_LINES][40]; bool special[TERM_LINES]; uint8_t count; uint32_t lastAdd; };

static void termGenLine(char* out, size_t outSize) {
    static const char* VERBS[] = { "INIT", "PROBE", "SCAN", "MOUNT", "AUTH", "PARSE", "TRACE", "PING", "SYNC", "LOAD" };
    static const char* NOUNS[] = { "kernel", "rf-stack", "node", "socket", "buffer", "daemon", "cache", "uplink", "packet", "handshake" };
    static const char* TAILS[] = { "OK", "DONE", "0x%02X", "READY", "--", "FAIL", "..." };
    const char* v  = VERBS[random(0, 10)];
    const char* n  = NOUNS[random(0, 10)];
    const char* tl = TAILS[random(0, 7)];
    char tbuf[12];
    if (strcmp(tl, "0x%02X") == 0) {
        snprintf(tbuf, sizeof(tbuf), "0x%02X", (unsigned)random(0, 256));
        tl = tbuf;
    }
    snprintf(out, outSize, "%-5s %-9s %s", v, n, tl);
}

// Rare easter-egg lines — a small chance each new line is one of these
// instead of the usual generated boot chatter, rendered in a
// different color so it actually stands out if you're watching.
static const char* TERM_EGG_LINES[] = {
    "POTSY WAS HERE",
    "// hi mom",
    "sudo make me a potswich",
    "ACCESS: GRANTED (nice)",
    "root@potsquad: <3",
    "you found the secret line",
};
static const uint8_t TERM_EGG_COUNT = sizeof(TERM_EGG_LINES) / sizeof(TERM_EGG_LINES[0]);

static void termAdvance(TermCol& c, uint32_t now, uint32_t interval) {
    if (now - c.lastAdd <= interval) return;
    c.lastAdd = now;
    if (c.count < TERM_LINES) c.count++;
    for (uint8_t i = TERM_LINES - 1; i > 0; i--) {
        memcpy(c.lines[i], c.lines[i - 1], sizeof(c.lines[i]));
        c.special[i] = c.special[i - 1];
    }
    if (random(0, 45) == 0) {
        strncpy(c.lines[0], TERM_EGG_LINES[random(0, TERM_EGG_COUNT)], sizeof(c.lines[0]) - 1);
        c.lines[0][sizeof(c.lines[0]) - 1] = '\0';
        c.special[0] = true;
    } else {
        termGenLine(c.lines[0], sizeof(c.lines[0]));
        c.special[0] = false;
    }
}

static void termRender(TFT_eSPI& t, const TermCol& c, int x, int yStart, int visLines) {
    for (uint8_t i = 0; i < visLines && i < c.count; i++) {
        uint16_t col;
        if (c.special[i]) {
            col = VAPOR_PINK;
        } else {
            uint8_t fade = 255 - i * (255 / (visLines > 0 ? visLines : 1));
            col = blend(BG, GREEN, fade);
        }
        t.setTextColor(col, BG);
        t.setCursor(x, yStart + i * 9);
        t.print(c.lines[i]);
    }
}

static TermCol* s_termCols = nullptr;
#if BG_STATIC_BUFFERS
// From the shared background arena above, like the rain: 2 x sizeof(TermCol)
// on a 320-wide board, and the heap has no block that size left by the time
// a background first draws. Only one background draws at a time, so this
// and the rain's buffer are the same bytes.
static_assert(sizeof(TermCol) * TERM_COLS <= BG_ARENA_BYTES,
              "the terminal's columns must fit the shared background arena");
#endif
static void releaseTerm() {
#if !BG_STATIC_BUFFERS
    if (s_termCols) { free(s_termCols); s_termCols = nullptr; }
#endif
}

void drawTerminalLog(TFT_eSPI& t, uint32_t now, int yStart, int yEnd) {
    if (!s_termCols) {
#if BG_STATIC_BUFFERS
        // A fresh TermCol in .bss is already zeroed, but the store outlives
        // the background being switched away from, so clear it here.
        s_termCols = reinterpret_cast<TermCol*>(bgBufArena);
        memset(s_termCols, 0, sizeof(TermCol) * TERM_COLS);
#else
        // calloc, not malloc: a TermCol is only correct starting empty, and
        // a static one used to get that for free.
        s_termCols = (TermCol*)calloc(TERM_COLS, sizeof(TermCol));
        if (!s_termCols) { t.fillRect(0, yStart, t.width(), yEnd - yStart, BG); return; }
#endif
    }
    TermCol* const cols = s_termCols;
    int w = t.width();
    int bandH = yEnd - yStart;
    if (bandH < 20) return;
    int visLines = bandH / 9;
    if (visLines > TERM_LINES) visLines = TERM_LINES;
    // Three only where they fit: a line is about 130 px, so 600 across.
    const uint8_t nCols = (TERM_COLS > 2 && w >= 600) ? 3 : 2;

    termAdvance(cols[0], now, 180);
    termAdvance(cols[1], now, 230);   // offset cadence so the two columns don't lock-step
    if (nCols > 2) termAdvance(cols[2], now, 205);

    t.fillRect(0, yStart, w, bandH, BG);
    t.setTextSize(1);
    t.setTextWrap(false);
    for (uint8_t k = 0; k < nCols; k++) {
        termRender(t, cols[k], k * w / nCols + 4, yStart, visLines);
        if (k) t.drawFastVLine(k * w / nCols, yStart, bandH, blend(BG, GREEN, 60));
    }

    // Rare dramatic beat: a full-width banner line flashes across both
    // columns for under a second, breaking the indifferent scroll with
    // an "something just happened" moment instead of an endless,
    // personality-free log.
    static bool     flashOn = false;
    static uint32_t flashStart = 0, flashNextAt = 0;
    static uint8_t  flashLine = 0;
    static bool     flashInited = false;
    static const char* const FLASH_LINES[] = {
        "ACCESS GRANTED", "INTRUSION DETECTED", "CONNECTION ESTABLISHED",
        "ROOT SHELL OPEN", "TRACE COMPLETE",
    };
    if (!flashInited) { flashNextAt = now + (uint32_t)random(6000, 14000); flashInited = true; }
    if (!flashOn && now >= flashNextAt) {
        flashOn = true;
        flashStart = now;
        flashLine = (uint8_t)random(0, 5);
    }
    if (flashOn) {
        if (now - flashStart < 900) {
            uint16_t col = ((now / 120) % 2) ? GREEN : blend(BG, GREEN, 150);
            t.fillRect(0, yStart + bandH / 2 - 6, w, 12, BG);
            t.setTextColor(col, BG);
            int mw = t.textWidth(FLASH_LINES[flashLine]);
            t.setCursor((w - mw) / 2, yStart + bandH / 2 - 4);
            t.print(FLASH_LINES[flashLine]);
        } else {
            flashOn = false;
            flashNextAt = now + (uint32_t)random(9000, 20000);
        }
    }

    // The magic word, over everything else the terminal has up.
    drawXyzzy(t, now, yStart, bandH);
}

// ---- FIREFLIES ---------------------------------------------------------
// A meadow at dusk, and the fireflies over it at three depths.
//
// This used to be forty single pixels on a flat black fill. It is a
// scene now, and the scene exists to give the light something to land
// on: far fireflies are sharp single points over the far field, mid
// ones are a small cross, and the near ones are soft blooms that light
// the grass beneath them. Sharpness is the distance cue.
//
// Everything soft here works BECAUSE of the palette rather than despite
// it. A firefly is yellow-green -- red and green -- and those are the
// two channels with eight levels on this panel. Every glow, halo and
// fog band that had to be fought through blue's four steps on the
// SNOWFALL sky gets a smooth falloff here for free.
static const uint8_t FF_FAR = 20, FF_MID = 14, FF_NEAR = 4;
// Each firefly has a home point it wanders around and a flight pattern
// that says how. They used to share one behaviour -- a drift and a
// bounce -- and forty of the same thing is a particle system, not a
// field of insects. Six patterns, assigned by hash, each with its own
// pulse period, is what makes them read as individuals.
struct Fly {
    float   x, y;         // where it is drawn
    float   hx, hy;       // the home point the pattern orbits
    float   vx;           // drift of the home point
    float   dx, dy;       // the darter's current dash
    float   ph, pk;       // phase, and a per-fly pulse period multiplier
    uint8_t tone, pat;
    bool    rolled;
};
// The flies themselves take turns in the background arena (see bgState).
// The clocks below stay plain statics: s_ffInit starting over re-arms them.

// ---- scene slice: FIREFLIES ---------------------------------------------------
namespace bgst_flies {
struct State {
    Fly  s_ffFar[FF_FAR] = {}, s_ffMid[FF_MID] = {}, s_ffNear[FF_NEAR] = {};
    bool s_ffInit = false;
};
}  // namespace bgst_flies
static uint32_t s_ffLastMs = 0;
// Events, each on its own clock. 0 in a *Start means not running.
static uint32_t s_ffWaveAt = 0,  s_ffWaveStart = 0;   // the sync ripple
static uint32_t s_ffGustAt = 0,  s_ffGustStart = 0;   // wind through the grass
static uint32_t s_ffEyesAt = 0,  s_ffEyesStart = 0;   // something in the treeline
static uint32_t s_ffLantAt = 0,  s_ffLantStart = 0;   // one passes close to the lens
static int      s_ffEyesX = 0, s_ffEyesY = 0;
static uint32_t s_ffEyesDrawnAt = 0;
static float    s_ffLantY = 0.0f;

static void ffSpawn(Fly& f, int w, int y0, int y1, float spd) {
    f.x  = f.hx = (float)random(0, w);
    f.y  = f.hy = (float)random(y0, y1);
    f.vx = (float)random(-100, 101) / 100.0f * spd;
    f.dx = 0.0f; f.dy = 0.0f;
    f.ph = (float)random(0, 6283) / 1000.0f;
    f.pk = 0.75f + (float)random(0, 66) / 100.0f;
    f.tone = (uint8_t)random(0, 3);
    f.pat  = (uint8_t)random(0, 6);
    f.rolled = false;
}
// The six patterns. All of them move the HOME point slowly and put the
// drawn position somewhere relative to it, so the wander is bounded
// and the wrap is clean.
//   0 hover    figure-eight around a creeping home
//   1 cruiser  steady drift with a slow rise and fall
//   2 bobber   mostly vertical, nine pixels of bob
//   3 spiral   circles a centre that slides along -- a loose helix
//   4 darter   holds still, dashes, holds again
//   5 J-flash  the real Photinus signature: rises in a hook while lit
static void ffStep(Fly& f, int w, int y0, int y1, float ds, float wind, uint32_t now) {
    const float t = (float)now / 1000.0f;
    switch (f.pat) {
        case 0:
            f.hx += f.vx * 0.25f * ds;
            f.x = f.hx + sinf(t * 0.9f + f.ph) * 8.0f;
            f.y = f.hy + sinf(t * 1.8f + f.ph) * 4.0f;
            break;
        case 1:
            f.hx += f.vx * 1.2f * ds;
            f.x = f.hx;
            f.y = f.hy + sinf(t * 0.7f + f.ph) * 5.0f;
            break;
        case 2:
            f.hx += f.vx * 0.3f * ds;
            f.x = f.hx;
            f.y = f.hy + sinf(t * 2.2f + f.ph) * 9.0f;
            break;
        case 3:
            f.hx += f.vx * 0.5f * ds;
            f.x = f.hx + cosf(t * 1.6f + f.ph) * 10.0f;
            f.y = f.hy + sinf(t * 1.6f + f.ph) * 6.0f;
            break;
        case 4: {
            const float c = fmodf(t * 0.7f + f.ph, 1.0f);
            if (c < 0.22f) { f.hx += f.dx * ds * 2.2f; f.hy += f.dy * ds * 2.2f; }
            else if (c > 0.97f && !f.rolled) {
                f.dx = (float)random(-50, 51) / 60.0f;
                f.dy = (float)random(-50, 51) / 90.0f;
                f.rolled = true;
            }
            if (c < 0.9f) f.rolled = false;
            f.x = f.hx; f.y = f.hy;
            break;
        }
        default: {
            f.hx += f.vx * 0.5f * ds;
            const float pu = 0.5f + 0.5f * sinf((float)now / (700.0f * f.pk) + f.ph * 3.0f);
            f.x = f.hx + pu * 3.0f;
            f.y = f.hy - pu * 10.0f;
            break;
        }
    }
    // The wind nudges them at a quarter of what it did. At full strength
    // a gust swept every firefly off the screen, which is not what wind
    // does to an insect that weighs nothing and is flying on purpose --
    // the grass shows the wind; the fireflies mostly ignore it.
    f.hx += wind * 0.25f * ds;
    if (f.hx < -4.0f)           f.hx = (float)w + 3.0f;
    if (f.hx > (float)w + 4.0f) f.hx = -3.0f;
    if (f.hy < (float)y0 + 4.0f) f.hy = (float)y0 + 4.0f;
    if (f.hy > (float)y1 - 4.0f) f.hy = (float)y1 - 4.0f;
}
static inline uint16_t ffTone(TFT_eSPI& t, uint8_t k) {
    return (k == 0) ? (uint16_t)0xDFE9
         : (k == 1) ? (uint16_t)0xFEC4
                    : (uint16_t)0x97ED;
}
static inline float ffPulse(const Fly& f, uint32_t now, float per) {
    // per is the depth's base period; pk spreads it per fly so no two
    // in the same plane ever blink in step for long.
    return 0.5f + 0.5f * sinf((float)now / (per * f.pk) + f.ph * 3.0f);
}
// The bloom. Two spans per row -- a wide dim one and a narrow bright one
// over it -- with the falloff dithered per row so the edge is a fade and
// not a ring. Radial, not just vertical: the outer span narrows with the
// circle and the inner one is half of it.
static void ffGlow(TFT_eSPI& t, int x, int y, int r, uint16_t col, uint16_t bg,
                   int str, int y0, int y1) {
    static const int8_t GD[4] = { -7, 3, 7, -3 };
    for (int dy = -r; dy <= r; dy++) {
        const int yy = y + dy;
        if (yy < y0 || yy >= y1) continue;
        const int half = (int)sqrtf((float)(r * r - dy * dy));
        if (half < 1) continue;
        const float fr = 1.0f - fabsf((float)dy) / (float)(r + 1);
        int ao = (int)(fr * fr * (float)str * 0.42f) + GD[yy & 3];
        int ai = (int)(fr * fr * (float)str)         + GD[yy & 3];
        if (ao > 255) ao = 255;
        if (ai > 255) ai = 255;
        if (ao > 3) t.drawFastHLine(x - half, yy, half * 2 + 1, blend(bg, col, (uint16_t)ao));
        const int ih = half / 2;
        if (ai > 3) t.drawFastHLine(x - ih, yy, ih * 2 + 1, blend(bg, col, (uint16_t)ai));
    }
}

void drawFireflies(TFT_eSPI& t, uint32_t now, int yStart, int yEnd) {
    bgst_flies::State& bgS = bgState<bgst_flies::State>(BGS_FIREFLIES);
    auto& s_ffFar = bgS.s_ffFar; auto& s_ffMid = bgS.s_ffMid; auto& s_ffNear = bgS.s_ffNear;
    auto& s_ffInit = bgS.s_ffInit;
    const int w = t.width();
    // Same floor rule as SNOWFALL, and for the same reason: stop a pixel
    // short of the counters, which are plain text with no outline. Also
    // s_bgTextTop rather than s_bgFloor for the same reason -- the soil band
    // is the thing being stopped, and nothing in this scene stands on it.
    const int yBot  = ((s_bgTextTop > yStart + 40 && s_bgTextTop <= yEnd) ? s_bgTextTop : yEnd) - 1;
    const int bandH = yBot - yStart;
    if (bandH < 40) return;
    const int horizon  = yStart + (bandH * 58) / 100;   // treeline stands here
    const int grassTop = yStart + (bandH * 78) / 100;   // near grass starts here

    if (!s_ffInit) {
        for (uint8_t i = 0; i < FF_FAR;  i++) ffSpawn(s_ffFar[i],  w, horizon + 2, grassTop - 2, 0.10f);
        for (uint8_t i = 0; i < FF_MID;  i++) ffSpawn(s_ffMid[i],  w, horizon - 14, yBot - 8, 0.16f);
        for (uint8_t i = 0; i < FF_NEAR; i++) ffSpawn(s_ffNear[i], w, horizon + 4, yBot - 6, 0.22f);
        s_ffLastMs = now;
        s_ffWaveAt = now + (uint32_t)random(9000, 16000);
        s_ffGustAt = now + (uint32_t)random(18000, 30000);
        s_ffEyesAt = now + (uint32_t)random(6500, 11000);
        s_ffLantAt = now + (uint32_t)random(20000, 34000);
        s_ffInit = true;
    }
    uint32_t dt = now - s_ffLastMs;
    if (dt > 200u) dt = 200u;
    const bool  step = (now != s_ffLastMs);
    if (step) s_ffLastMs = now;
    const float ds = (float)dt / 16.0f;

    // ---- the slow things ----------------------------------------------
    // Dusk. 1 is the warm horizon just after sunset, 0 is full night;
    // it swings between them over about two and a half minutes, and the
    // stars come out as it goes.
    const float dusk = 0.5f + 0.5f * cosf((float)now / 26000.0f);
    // Wind: a small ambient breeze, and a gust every twenty-odd seconds
    // that ramps up over a second and a half and dies away again.
    float wind = sinf((float)now / 3000.0f) * 0.12f;
    if (step) {
        if (!s_ffGustStart && now >= s_ffGustAt) s_ffGustStart = now;
        if (!s_ffWaveStart && now >= s_ffWaveAt) s_ffWaveStart = now;
        if (!s_ffEyesStart && now >= s_ffEyesAt) { s_ffEyesStart = now; s_ffEyesX = random(24, w - 24); }
        if (!s_ffLantStart && now >= s_ffLantAt) { s_ffLantStart = now; s_ffLantY = (float)random(grassTop - 10, yBot - 14); }
    }
    if (s_ffGustStart) {
        const float gk = (float)(now - s_ffGustStart) / 3500.0f;
        if (gk >= 1.0f) { s_ffGustStart = 0; s_ffGustAt = now + (uint32_t)random(18000, 34000); }
        else wind += sinf(gk * 3.14159f) * 1.0f;
    }
    float waveT = -1.0f;
    if (s_ffWaveStart) {
        waveT = (float)(now - s_ffWaveStart) / 2400.0f;
        if (waveT > 1.15f) { s_ffWaveStart = 0; s_ffWaveAt = now + (uint32_t)random(11000, 20000); waveT = -1.0f; }
    }

    if (step) {
        for (uint8_t i = 0; i < FF_FAR;  i++) ffStep(s_ffFar[i],  w, horizon + 2,  grassTop - 2, ds * 0.5f, wind * 0.4f, now);
        for (uint8_t i = 0; i < FF_MID;  i++) ffStep(s_ffMid[i],  w, horizon - 14, yBot - 8,     ds,        wind,        now);
        for (uint8_t i = 0; i < FF_NEAR; i++) ffStep(s_ffNear[i], w, horizon + 4,  yBot - 6,     ds * 1.5f, wind * 1.4f, now);
    }

    // ---- sky ------------------------------------------------------------
    // Blue kept over 42 at both ends so it lands on 85 rather than 0 --
    // the same trap the SNOWFALL sky fell into first. The horizon swings
    // from a warm dusk purple to a cooler night blue with `dusk`.
    const uint16_t skyTop = (uint16_t)0x084C;
    const uint16_t skyHor = blend((uint16_t)0x2991, (uint16_t)0x816C,
                                  (uint16_t)(dusk * 255.0f));
    static const int8_t SKY_DITH[4] = { -9, 4, 9, -4 };
    const int skyH = horizon - yStart;
    for (int y = DrawBand::top(yStart); y < DrawBand::bot(horizon); y++) {
        int k = ((y - yStart) * 255) / (skyH > 1 ? skyH - 1 : 1) + SKY_DITH[(y - yStart) & 3];
        if (k < 0) k = 0;
        if (k > 255) k = 255;
        t.drawFastHLine(0, y, w, blend(skyTop, skyHor, (uint16_t)k));
    }
    auto skyAt = [&](int y) -> uint16_t {
        int k = ((y - yStart) * 255) / (skyH > 1 ? skyH - 1 : 1);
        if (k < 0) k = 0;
        if (k > 255) k = 255;
        return blend(skyTop, skyHor, (uint16_t)k);
    };

    // Stars come out as the dusk fades. Twinkling on individual periods.
    const float starVis = (1.0f - dusk) * (1.0f - dusk);
    if (starVis > 0.04f) {
        for (uint8_t i = 0; i < 26; i++) {
            uint32_t h = (uint32_t)(i + 5) * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
            const int sx = (int)(h % (uint32_t)w);
            const int sy = yStart + 2 + (int)((h >> 11) % (uint32_t)(skyH > 24 ? skyH - 20 : 4));
            const float tw = 0.5f + 0.5f * sinf((float)now / (700.0f + (float)(h % 800u)) + (float)i);
            t.drawPixel(sx, sy, blend(skyAt(sy), WHITE, (uint16_t)(starVis * (70.0f + tw * 150.0f))));
        }
    }

    // The moon, low and to the right, with a halo. The halo is per-row
    // -- sampled against the sky AT THAT ROW -- which is the thing the
    // SNOWFALL moon never got because its three attempts all sampled the
    // sky once. And it pushes red and green rather than blue, so the
    // falloff has eight steps to work with instead of four.
    {
        const int mx = (w * 79) / 100, my = yStart + (skyH * 22) / 100;
        const int hr = 13;
        for (int dy = -hr; dy <= hr; dy++) {
            const int yy = my + dy;
            if (yy < yStart || yy >= horizon) continue;
            const int half = (int)sqrtf((float)(hr * hr - dy * dy));
            const float fr = 1.0f - fabsf((float)dy) / (float)(hr + 1);
            int a = (int)(fr * fr * 70.0f) + SKY_DITH[yy & 3];
            if (a <= 2) continue;
            const uint16_t sk = skyAt(yy);
            const uint16_t warm = blend(sk, (uint16_t)0xFF99, (uint16_t)a);
            t.drawFastHLine(mx - half, yy, half * 2 + 1, warm);
        }
        t.fillCircle(mx, my, 5, (uint16_t)0xEF7A);
        t.fillCircle(mx - 2, my - 1, 2, (uint16_t)0xCE56);
        t.drawCircle(mx, my, 5, (uint16_t)0xDED6);
    }

    // ---- treeline -----------------------------------------------------
    // Ragged black silhouette: a base row of wide blocks and a spike
    // above every other one. Pure silhouette -- no detail survives this
    // dark anyway, and the uneven top edge is all that reads.
    {
        const uint16_t tree = (uint16_t)0x0041;
        for (int x = 0; x < w; x += 8) {
            uint32_t h = (uint32_t)(x / 8 + 40) * 2654435761u; h ^= h >> 13;
            const int hh = 6 + (int)(h % 14u);
            t.fillRect(x, horizon - hh, 8, hh + 2, tree);
            if ((h & 2u) != 0u) t.fillRect(x + 2 + (int)(h % 3u), horizon - hh - 5, 3, 6, tree);
        }
    }

    // Something in the trees: two red eyes for five seconds, with one blink.
    // They are Mothman's, and a tap on them while they show finds him (see
    // mothmanEyesTap()). Only the visible pair can be tapped, including when
    // the screen is drawn in two bands. Once he is found they come back as
    // the old green ones, and take no taps.
    s_ffEyesDrawnAt = 0;
    if (s_ffEyesStart) {
        const uint32_t age = now - s_ffEyesStart;
        if (age > 5000u) {
            s_ffEyesStart = 0;
            s_ffEyesAt = now + (uint32_t)random(9000, 16000);
        } else if (age < 2350u || age >= 2500u) {
            const bool found = Potsy::mothmanUnlocked();
            s_ffEyesY = horizon - 9;
            for (int side : {-1, 1}) {
                const int x = s_ffEyesX + 5 * side;
                t.fillCircle(x, s_ffEyesY, 3, found ? 0x3243 : 0x5800);
                t.fillCircle(x, s_ffEyesY, 2, found ? 0x97ED : 0xFA08);
            }
            if (!found) s_ffEyesDrawnAt = now;
        }
    }

    // ---- the far field, and the mist on it ----------------------------
    const uint16_t field = (uint16_t)0x0941;
    t.fillRect(0, horizon, w, grassTop - horizon, field);
    // Two fog bands drifting at different speeds, thicker low down. A
    // firefly inside one stops being a point and becomes a halo.
    const uint16_t fog = (uint16_t)0x634F;
    auto fogAt = [&](int y) -> float {
        float f = 0.0f;
        for (uint8_t b = 0; b < 2; b++) {
            const float cy = (float)grassTop - 9.0f - (float)b * 9.0f
                           + sinf((float)now / (2600.0f + (float)b * 900.0f)) * 3.0f;
            const float th = 6.0f + (float)b * 2.0f;
            const float d = fabsf((float)y - cy) / th;
            if (d < 1.0f) f += (1.0f - d) * (0.55f - (float)b * 0.2f);
        }
        return f > 1.0f ? 1.0f : f;
    };
    for (int y = DrawBand::top(horizon + 2); y < DrawBand::bot(grassTop); y++) {
        const float f = fogAt(y);
        if (f < 0.04f) continue;
        int a = (int)(f * 120.0f) + SKY_DITH[y & 3] / 2;
        if (a < 2) continue;
        t.drawFastHLine(0, y, w, blend(field, fog, (uint16_t)a));
    }

    // Far fireflies: single pixels over the far field. In the fog they
    // bloom into small halos instead.
    for (uint8_t i = 0; i < FF_FAR; i++) {
        const Fly& f = s_ffFar[i];
        const float pu = ffPulse(f, now, 1000.0f);
        if (pu < 0.35f) continue;
        const int x = (int)f.x, y = (int)f.y;
        const float fg = fogAt(y);
        if (fg > 0.3f) ffGlow(t, x, y, 3, ffTone(t, f.tone), blend(field, fog, (uint16_t)(fg * 120.0f)),
                              (int)(pu * 150.0f), horizon, grassTop);
        else t.drawPixel(x, y, blend(field, ffTone(t, f.tone), (uint16_t)(pu * 230.0f)));
    }

    // ---- the near grass ------------------------------------------------
    const uint16_t soil  = (uint16_t)0x00E1;
    const uint16_t blade = (uint16_t)0x0A02;
    t.fillRect(0, grassTop, w, yBot - grassTop, soil);

    // Where the near light is, for the grass to read. The lantern counts
    // as a fifth, brighter source while it is passing.
    struct Lamp { int x, y; float s; uint8_t tone; };
    Lamp lamps[FF_NEAR + 1];
    uint8_t nl = 0;
    for (uint8_t i = 0; i < FF_NEAR; i++) {
        const float pu = ffPulse(s_ffNear[i], now, 650.0f);
        if (pu > 0.4f) lamps[nl++] = { (int)s_ffNear[i].x, (int)s_ffNear[i].y, pu, s_ffNear[i].tone };
    }
    float lantK = -1.0f;
    int   lantX = 0;
    if (s_ffLantStart) {
        lantK = (float)(now - s_ffLantStart) / 7000.0f;
        if (lantK >= 1.0f) { s_ffLantStart = 0; s_ffLantAt = now + (uint32_t)random(24000, 40000); lantK = -1.0f; }
        else {
            lantX = (int)(-20.0f + lantK * (float)(w + 40));
            lamps[nl++] = { lantX, (int)s_ffLantY, 1.3f, 1 };
        }
    }

    // Blades, one every four pixels, hashed heights. A gust leans them.
    // Each blade takes its colour from the nearest bright near firefly:
    // that tint, falling off with distance, is the light landing on the
    // grass, and it costs nothing because the blades were being drawn
    // anyway.
    for (int x = 0; x < w; x += 4) {
        uint32_t h = (uint32_t)(x / 4 + 9) * 2654435761u; h ^= h >> 13;
        const int bh = 3 + (int)(h % 7u);
        uint16_t c = blade;
        float best = 0.0f; uint8_t bt = 0;
        for (uint8_t i = 0; i < nl; i++) {
            const float dx = (float)(x - lamps[i].x), dy = (float)(yBot - bh - lamps[i].y);
            const float d = sqrtf(dx * dx + dy * dy) / 30.0f;
            if (d < 1.0f) { const float v = (1.0f - d) * lamps[i].s; if (v > best) { best = v; bt = lamps[i].tone; } }
        }
        if (best > 0.02f) c = blend(blade, ffTone(t, bt), (uint16_t)(best * 190.0f));
        const int lean = (int)(wind * (3.0f + (float)(h % 4u)));
        if (lean) t.drawLine(x, yBot, x + lean, yBot - bh, c);
        else      t.drawFastVLine(x, yBot - bh, bh, c);
    }

    // ---- mid fireflies: a small cross, over the grass ----------------
    for (uint8_t i = 0; i < FF_MID; i++) {
        const Fly& f = s_ffMid[i];
        const float pu = ffPulse(f, now, 800.0f);
        if (pu < 0.3f) continue;
        const int x = (int)f.x, y = (int)f.y;
        const uint16_t bg = (y < horizon) ? skyAt(y) : ((y < grassTop) ? field : soil);
        const uint16_t c = blend(bg, ffTone(t, f.tone), (uint16_t)(pu * 255.0f));
        if (fabsf(wind) > 0.4f) t.drawFastHLine(x - (int)(wind * 10.0f), y, (int)fabsf(wind * 10.0f), blend(bg, c, 110));
        t.drawFastHLine(x - 1, y, 3, c);
        t.drawFastVLine(x, y - 1, 3, c);
    }

    // ---- near fireflies: the blooms -----------------------------------
    for (uint8_t i = 0; i < FF_NEAR; i++) {
        const Fly& f = s_ffNear[i];
        const float pu = ffPulse(f, now, 650.0f);
        if (pu < 0.2f) continue;
        const int x = (int)f.x, y = (int)f.y;
        const uint16_t bg = (y < grassTop) ? field : soil;
        ffGlow(t, x, y, 5, ffTone(t, f.tone), bg, (int)(pu * 255.0f), horizon, yBot);
        t.drawFastHLine(x - 1, y, 3, blend(WHITE, ffTone(t, f.tone), 90));
        t.drawFastVLine(x, y - 1, 3, blend(WHITE, ffTone(t, f.tone), 90));
    }

    // One passes close to the lens now and then: a big soft bloom with a
    // faint horizontal flare across the frame.
    if (lantK >= 0.0f) {
        const float ed = (lantK < 0.15f) ? lantK / 0.15f : ((lantK > 0.85f) ? (1.0f - lantK) / 0.15f : 1.0f);
        const int ly = (int)s_ffLantY;
        const uint16_t lc = ffTone(t, 1);
        const uint16_t bg = (ly < grassTop) ? field : soil;
        t.drawFastHLine(lantX - 44, ly, 88, blend(bg, lc, (uint16_t)(ed * 60.0f)));
        ffGlow(t, lantX, ly, 9, lc, bg, (int)(ed * 255.0f), horizon, yBot);
        t.fillRect(lantX - 1, ly - 1, 3, 3, blend(WHITE, lc, 60));
    }

    // ---- the sync ripple ------------------------------------------------
    // Every so often the whole field flashes together in a travelling
    // wave. It was the one good idea in the old version, so it stays:
    // anything within the band gets a hot white core for a moment.
    if (waveT >= 0.0f) {
        auto hit = [&](const Fly& f, int cross) {
            const float xn = f.x / (float)w;
            if (fabsf(xn - waveT) >= 0.07f) return;
            const int x = (int)f.x, y = (int)f.y;
            if (cross) { t.drawFastHLine(x - 2, y, 5, WHITE); t.drawFastVLine(x, y - 2, 5, WHITE); }
            else t.drawPixel(x, y, WHITE);
        };
        for (uint8_t i = 0; i < FF_FAR;  i++) hit(s_ffFar[i],  0);
        for (uint8_t i = 0; i < FF_MID;  i++) hit(s_ffMid[i],  1);
        for (uint8_t i = 0; i < FF_NEAR; i++) hit(s_ffNear[i], 1);
    }

    // Below the scene's own floor, the soil carries on to the bottom of the
    // band: the counters sit on dark plates of their own, and a black shelf
    // under the grass read as the scene running out.
    if (yEnd > yBot) t.fillRect(0, yBot, w, yEnd - yBot, (uint16_t)0x00E1);
}

// ---- tappable background bits -----------------------------------------
// The werewolf's speech bubble is PUBLISHED rather than drawn where it
// is computed. drawFire is the background: ui_clear paints Potsy over
// it, then the idle-event flourishes, then the ALL CLEAR headline -- so
// a bubble drawn inside drawFire ends up underneath the mascot, and for
// text that does not read as depth, it reads as a rendering fault. It is
// the same reason ALL CLEAR is drawn after Potsy rather than before.
//
// Stale for the same reason the moon below is: if the background is
// switched away from FIRE mid-howl, nothing clears these, so the
// overlay checks the timestamp before it trusts them.
static int      s_wolfSayX = -1, s_wolfSayY = -1;
static int      s_wolfSayKind = 0;
static float    s_wolfHowlK = 0.0f;
static int      s_wolfSayW = 0, s_wolfSayTop = 0;
static uint32_t s_wolfSayAt = 0;

// drawFire publishes its moon here every frame it draws one, and
// backgroundTap() below tests against that. The timestamp matters: a
// moon position left over from a background that is no longer on screen
// must not stay tappable, and drawFire is simply not called once the
// user cycles away.
static int      s_moonX = -1, s_moonY = -1, s_moonR = 0;
static uint32_t s_moonAt = 0;

// Five taps, each within MOON_TAP_WINDOW of the one before, summon the
// werewolf. The window is what makes it a deliberate act rather than an
// accumulation: a tap now and a tap five minutes from now should not
// count toward the same thing. It was ten; five is still a drum roll and
// nobody hits it by accident, because the window does that work, not the
// count.
static const uint32_t MOON_TAP_WINDOW = 2500;
static const uint8_t  MOON_TAPS_NEEDED = 5;
static uint8_t  s_moonTaps  = 0;
static uint32_t s_moonTapAt = 0;
static uint32_t s_wolfAt    = 0;      // 0 = no werewolf on stage
static bool     s_wolfSummonPending = false;

// Stage timings, all eased into each other. Nothing here pops: that is
// the whole lesson of the tree that used to strobe in this same scene.
static const uint32_t WOLF_EYES = 1300;   // eyes fade up in the dark
static const uint32_t WOLF_BODY = 1100;   // silhouette resolves around them
static const uint32_t WOLF_HOLD = 2600;   // it just stands there
// The howl is now a shaped move rather than a linear ramp: COIL is the
// crouch he gathers on, RISE is the snap up into the note, and whatever
// is left of WOLF_HOWL is the note held. Longer than it was because the
// SKID line no longer overlaps it -- the howl finally has the stage to
// itself and needs room to land, plus its echoes.
static const uint32_t WOLF_COIL = 420;    // crouch and gather
static const uint32_t WOLF_RISE = 380;    // snap up into the note
static const uint32_t WOLF_HOWL = 2400;   // head goes back
static const uint32_t WOLF_GONE = 1500;   // fades back into the dark
static const uint32_t WOLF_TOTAL = WOLF_EYES + WOLF_BODY + WOLF_HOLD +
                                   WOLF_HOWL + WOLF_GONE;


// ---- fire heat grid owner (PotsWatch's releaseFire, lifted with the scene)
// Single place that maps the Settings background choice onto a
// renderer. Lifted out of uiClearTick(), which owned it while CLEAR was
// the only screen with a live backdrop.
// The fire background's heat grid: 6.4 KB on a 2.8" board, and for years a
// fixed cost whether or not anyone had ever picked FIRE. It is taken from
// the heap the first time fire draws and given back the moment another
// background is chosen, so a board that never shows fire never pays for it.
static uint8_t* s_fireHeat   = nullptr;
static bool     s_fireInited = false;
#if BG_STATIC_BUFFERS
// 80 x 80 = 6.4 KB, and the same measured reason as the rain's buffer above.
// This one is exactly the shared arena (BG_ARENA_BYTES is its size), which is
// what makes the other two fit for free.
static_assert((size_t)(SQW_BG_MAX_W / 4) * 80 == BG_ARENA_BYTES,
              "the fire's heat grid sizes the shared background arena");
#endif
static void releaseFire() {
    s_fireInited = false;
#if !BG_STATIC_BUFFERS
    if (s_fireHeat) { free(s_fireHeat); s_fireHeat = nullptr; }
#endif
}

// ---- scene slice: FIRE ----------------------------------------------
static inline int fireRand(int lo, int hi) {   // [lo, hi), like random()
    uint32_t x = s_fireRng;
    if (!x) x = (uint32_t)random(1, 0x7FFFFFFF);
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s_fireRng = x;
    return lo + (int)(((uint64_t)x * (uint32_t)(hi - lo)) >> 32);
}

namespace bgst_fire {
static const int CW = 4;
static const int MAXFW = SQW_BG_MAX_W / CW;          // see drawFire()
static const uint8_t NSRC = 7 * SQW_BG_DENSITY;
static const uint8_t HEAT_MAX = 48;
static const uint8_t NSTARS = 12;
static const uint8_t NE = 8 * SQW_BG_DENSITY;
// The heat grid itself is not in here: it is a heap block, s_fireHeat.
struct State {
    float    acc[MAXFW] = {};
    float    srcX[NSRC] = {}, srcPhase[NSRC] = {}, srcFreq[NSRC] = {}, srcJitterPh[NSRC] = {};
    bool     srcInited = false;
    uint16_t fireLUT[HEAT_MAX + 1] = {};
    uint16_t lutBG = 0xFFFF;
    float    litSmooth = 0.0f;
    uint8_t  skyX[NSTARS] = {}, skyY[NSTARS] = {}, skyPh[NSTARS] = {};
    bool     skyInited = false;
    float    ex[NE] = {}, ey[NE] = {}, evy[NE] = {};
    bool     emberInited = false;
};
}  // namespace bgst_fire

void drawFire(TFT_eSPI& t, uint32_t now, int yStart, int yEnd) {
#if defined(CYD)
    // Not built on CYD: five animated backdrops cost ~48 KB and the board has
    // no room in the OTA slot. Settings::backgroundSelectable() keeps this one
    // out of the picker and load() moves anyone saved onto it, so all this body
    // has left to do is keep the call sites compiling.
    drawFireflies(t, now, yStart, yEnd);
#else
    bgst_fire::State& bgS = bgState<bgst_fire::State>(BGS_FIRE);
    using bgst_fire::CW;
    // Grid is sized to the widest panel the build can actually run on.
    // fw below is w/CW, so the cap only ever binds at the panel's own
    // width: 480px on cyd35 needs 120 cells, but every shipping board
    // is a 240x320 panel whose longest side is 320 -- 80 cells. Sizing
    // all builds for cyd35 left columns 80..119 of the heat grid (3200
    // bytes) allocated and never once written or read, since fw simply
    // never reaches them there. MAXFH stays 80 for both: the tallest
    // band any board renders is 320px, which is the same 80 cells.
    // SQW_BG_MAX_W gives 80 cells on those boards and 120 on cyd35, as
    // before, and 160 on the Tab5, whose 640px band was half empty at 80.
    // Its height is the same 160 so the grid also covers the band when the
    // Tab5 turns portrait (640 tall).
    using bgst_fire::MAXFW;
    static const int MAXFH = (SQW_BG_MAX_W > 480) ? SQW_BG_MAX_W / CW : 80;
    static_assert((size_t)MAXFW * MAXFH <= BG_ARENA_BYTES,
                  "the fire's heat grid must fit the shared background arena");
    if (!s_fireHeat) {
#if BG_STATIC_BUFFERS
        s_fireHeat = bgBufArena;
        s_fireInited = false;
#else
        s_fireHeat = (uint8_t*)malloc(MAXFW * MAXFH);
        if (!s_fireHeat) { t.fillRect(0, yStart, t.width(), yEnd - yStart, BG); return; }
        s_fireInited = false;
#endif
    }
    uint8_t* const   heat = s_fireHeat;
    auto&            acc = bgS.acc;
    bool&            inited = s_fireInited;
    // Independent flame sources, each with its own flicker rate and
    // phase — a shared single traveling wave here is exactly what made
    // the old version look like one repeating pattern sliding sideways
    // instead of separate flames. Each source also jitters its own
    // base position a little so the flames don't sit glued in place.
    using bgst_fire::NSRC;                            // the same flame width on a wider band
    auto& srcX = bgS.srcX; auto& srcPhase = bgS.srcPhase;
    auto& srcFreq = bgS.srcFreq; auto& srcJitterPh = bgS.srcJitterPh;
    auto& srcInited = bgS.srcInited;

    int w = t.width();
    int bandH = yEnd - yStart;
    if (bandH < 20) return;
    int fw = w / CW;     if (fw > MAXFW) fw = MAXFW;
    int fh = bandH / CW; if (fh > MAXFH) fh = MAXFH;
    if (fw < 2 || fh < 2) return;

    if (!inited) { memset(heat, 0, MAXFW * MAXFH); inited = true; }
    if (!srcInited) {
        for (uint8_t i = 0; i < NSRC; i++) {
            srcX[i]       = (i + 0.5f) * fw / (float)NSRC + (float)random(-2, 3);
            srcPhase[i]   = (float)random(0, 6283) / 1000.0f;
            srcFreq[i]    = 180.0f + (float)random(0, 220);
            srcJitterPh[i]= (float)random(0, 6283) / 1000.0f;
        }
        srcInited = true;
    }

    // Colour ramp as a table instead of a branch chain plus color565
    // arithmetic per cell. Heat only spans 0..HEAT_MAX, so the whole
    // ramp is 49 RGB triples -- 147 bytes -- and the draw loop below
    // becomes a single indexed load with no arithmetic at all. Stored
    // packed rather than as components because the dither below works
    // in heat space, not colour space, so nothing downstream needs the
    // channels. Rebuilt when the palette changes, since the smoke tier
    // fades to BG and BG is a runtime theme variable, not a constant.
    // Same 4x4 ordered pattern ditherRGB uses; >>2 in the draw loop
    // scales it to roughly -2..+1 heat units, which is a fraction of a
    // colour step on the ramp.
    static const int8_t FIRE_BAYER[16] = { -8,  0, -6,  2,
                                            4, -4,  6, -2,
                                           -5,  3, -7,  1,
                                            7, -1,  5, -3 };
    using bgst_fire::HEAT_MAX;
    auto& fireLUT = bgS.fireLUT;
    auto& lutBG = bgS.lutBG;
    if (lutBG != BG) {
        const float bgR = (float)((BG >> 8) & 0xF8);
        const float bgG = (float)((BG >> 3) & 0xFC);
        const float bgB = (float)((BG << 3) & 0xF8);
        for (int v = 0; v <= HEAT_MAX; v++) {
            float r, g, b;
            if (v < 9) {
                // Faint drifting smoke fringe instead of a hard cutoff
                // straight to background — this is what actually reads
                // as smoke rather than the flame just vanishing.
                const float k = (float)(v * 28) / 255.0f;
                r = bgR + (60.0f - bgR) * k;
                g = bgG + (60.0f - bgG) * k;
                b = bgB + (75.0f - bgB) * k;
            } else if (v < 22) {
                r = 60.0f + (v - 9) * 15.0f; g = 0.0f; b = 0.0f;
            } else if (v < 36) {
                r = 255.0f; g = (v - 22) * 18.0f; b = 0.0f;
            } else {
                r = 255.0f; g = 200.0f + (v - 36) * 4.0f; b = (v - 36) * 18.0f;
            }
            fireLUT[v] = t.color565((uint8_t)(r < 0.0f ? 0.0f : (r > 255.0f ? 255.0f : r)),
                                    (uint8_t)(g < 0.0f ? 0.0f : (g > 255.0f ? 255.0f : g)),
                                    (uint8_t)(b < 0.0f ? 0.0f : (b > 255.0f ? 255.0f : b)));
        }
        lutBG = BG;
    }

    // Wind. The propagation step below used to drift each cell by a
    // symmetric random(-1,2), so the fire had no net lean at any
    // moment -- which is most of why it read as an effect rather than
    // a fire. Three sines at different periods give a slow prevailing
    // direction with gusts riding on it, and no repeat on a period
    // anyone is going to notice.
    float windF = sinf((float)now / 4300.0f) * 0.55f
                + sinf((float)now / 1600.0f + 1.7f) * 0.30f
                + sinf((float)now /  610.0f + 3.1f) * 0.15f;
    if (windF >  1.0f) windF =  1.0f;
    if (windF < -1.0f) windF = -1.0f;
    // 72 here originally, which was a smear rather than a lean: at that
    // rate most cells in a row stepped the same way every row, and heat
    // travelled sideways faster than it rose, breaking the flames into
    // horizontal streaks. A fifth of cells is enough to read as wind.
    const int windChance = (int)(fabsf(windF) * 22.0f);
    const int windDir    = (windF > 0.0f) ? 1 : -1;

    // The heat field is a per-frame simulation: stepping it again for the
    // next framebuffer window of the same frame would make the windows of a
    // banded panel disagree. s_animK is 0 on those later windows.
    auto& litSmooth = bgS.litSmooth;
    if (s_animK > 0.0f) {
    // Seed the bottom row from the sum of all independent sources
    // (Gaussian-ish falloff around each), instead of one shared wave —
    // this is what makes each flame flicker on its own schedule.
    memset(acc, 0, sizeof(float) * fw);
    float sigma = (fw / (float)NSRC) * 0.6f;
    if (sigma < 1.0f) sigma = 1.0f;
    for (uint8_t i = 0; i < NSRC; i++) {
        float jitter = sinf((float)now / 900.0f + srcJitterPh[i] * 3.1f) * 1.4f;
        float sx = srcX[i] + jitter;
        float flick = 0.5f + 0.5f * sinf((float)now / srcFreq[i] + srcPhase[i]);
        for (int x = 0; x < fw; x++) {
            float dx = x - sx;
            float g = 1.0f - fabsf(dx) / sigma;
            if (g > 0.0f) acc[x] += g * flick;
        }
    }
    // The howl drives the fire. Computed up here rather than down in the
    // werewolf block because the seed row is written before that runs,
    // and a surge has to go into the FUEL -- painting brighter flame on
    // top would just be a tint, where feeding the seed lets the heat
    // propagate up through the sim on its own and settle afterwards.
    float wolfSurge = 0.0f;
    if (s_wolfAt) {
        const uint32_t we = now - s_wolfAt;
        const uint32_t hs = WOLF_EYES + WOLF_BODY + WOLF_HOLD + WOLF_COIL;
        const uint32_t he = WOLF_EYES + WOLF_BODY + WOLF_HOLD + WOLF_HOWL;
        if (we > hs && we < he) {
            const uint32_t hh = we - hs;
            wolfSurge = (hh < WOLF_RISE) ? (float)hh / (float)WOLF_RISE : 1.0f;
            const uint32_t tail = WOLF_HOWL - WOLF_COIL;
            if (hh > tail - 600u) wolfSurge *= 1.0f - (float)(hh - (tail - 600u)) / 600.0f;
            if (wolfSurge < 0.0f) wolfSurge = 0.0f;
        }
    }

    float litSum = 0.0f;
    // A bed of coals under the text. The band runs to the bottom of the
    // screen now, behind the counters and the buttons; seeding only the last
    // row put the flames' base down there and cut their reach by the same
    // amount. So every row from the counters down is fuel, and the flames
    // rise from the top of it, where the numbers begin. On screens with no
    // text line (the menus) it is the one row it always was.
    int bedRows = 1;
    if (s_bgTextTop > yStart && s_bgTextTop < yEnd) bedRows = (yEnd - s_bgTextTop) / CW;
    if (bedRows > fh / 3) bedRows = fh / 3;
    if (bedRows < 1) bedRows = 1;
    for (int x = 0; x < fw; x++) {
        float v = acc[x];
        if (v > 1.25f) v = 1.25f;
        // 0.25, not 0.6. At 0.6 the surge roughly doubled the flame
        // height and washed straight up over the counter rows -- the
        // howl has to lift the fire, not set the whole screen on fire.
        float bf = 48.0f * (v / 1.25f) * (1.0f + wolfSurge * 0.25f);
        if (bf > (float)HEAT_MAX) bf = (float)HEAT_MAX;
        uint8_t base = (uint8_t)bf;
        heat[(fh - 1) * MAXFW + x] = (fireRand(0, 6) == 0) ? 0 : base;
        // The bed above the seed row: glowing rather than blazing, and a
        // little uneven, so it reads as coals and not as a solid bar.
        for (int r = 1; r < bedRows; r++) {
            const int coal = (int)base - fireRand(4, 14);
            heat[(fh - 1 - r) * MAXFW + x] = (uint8_t)(coal < 0 ? 0 : coal);
        }
        litSum += (float)base;
    }

    // How hard the fire is burning this frame, 0..1, smoothed so the
    // scene lighting below flickers rather than strobes. Taken from
    // the seed row because that is the fuel, and it leads the visible
    // flame by the few frames heat takes to propagate up.
    float lit = litSum / ((float)fw * 34.0f);
    if (lit > 1.0f) lit = 1.0f;
    litSmooth += (lit - litSmooth) * 0.25f;

    // Propagate upward with random decay and a little horizontal drift
    // — the classic Doom-fire trick. Decay range is the actual height
    // control: lower average decay means more rows of upward travel
    // before a column's heat hits zero, so flames reach further up the
    // band. Leave the seed intensity (48, just above) alone -- the
    // colour ramp is calibrated against that exact max and raising it
    // would run off the end of the table.
    //
    // Decay is heat-dependent, and deliberately only at the bottom of
    // the range: anything with life left in it keeps the original
    // random(0,3) and only the already-dying fringe below 10 cools
    // faster. Two earlier attempts got this wrong in both directions --
    // slowing the hot core raised flame height everywhere and the fire
    // climbed the whole band, then speeding up every cool cell thinned
    // the flames out because most cells are cool most of the time.
    // Touching only the fringe tightens the haze between tongues and
    // leaves the flame body exactly as it was.
    for (int y = 0; y < fh - bedRows; y++) {
        for (int x = 0; x < fw; x++) {
            int drift = fireRand(-1, 2);
            if (windChance > 0 && fireRand(0, 100) < windChance) drift += windDir;
            // Reflect at the edges rather than clamp. Clamping means a
            // cell at the downwind edge samples nx == itself every row,
            // so that column stops mixing sideways and becomes a solid
            // vertical bar that flashes on and off as the wind reverses.
            // Symmetric drift hid this; a prevailing wind exposes it.
            // Reflection keeps sampling inward, so the edge mixes like
            // everywhere else.
            int nx = x + drift;
            if (nx < 0)   nx = -nx;
            if (nx >= fw) nx = 2 * fw - 2 - nx;
            if (nx < 0)   nx = 0;
            if (nx >= fw) nx = fw - 1;
            int src = heat[(y + 1) * MAXFW + nx];
            int decay = (src < 10) ? fireRand(0, 4) : fireRand(0, 3);
            int val = src - decay;
            if (val < 0) val = 0;
            heat[y * MAXFW + x] = (uint8_t)val;
        }
    }
    }  // s_animK > 0: heat simulation advanced once for this frame

    // One clear for the whole band, so everything below can be drawn in
    // depth order -- sky, then the tree, then the flames over both --
    // and the fire loop can skip cold cells instead of painting them.
    t.fillRect(0, yStart, w, bandH, BG);

    // Night sky. Drawn before the flames, so a star is hidden by fire
    // or smoke simply because the fire paints over it later -- no heat
    // test needed. Same twinkle mechanic as drawSunsetSky.
    using bgst_fire::NSTARS;
    auto& skyX = bgS.skyX; auto& skyY = bgS.skyY; auto& skyPh = bgS.skyPh;
    auto& skyInited = bgS.skyInited;
    if (!skyInited) {
        for (uint8_t i = 0; i < NSTARS; i++) {
            skyX[i]  = (uint8_t)random(2, w > 2 ? w - 2 : w);
            skyY[i]  = (uint8_t)(yStart + random(0, bandH * 2 / 3));
            skyPh[i] = (uint8_t)random(0, 256);
        }
        skyInited = true;
    }
    for (uint8_t i = 0; i < NSTARS; i++) {
        uint32_t tw = (now / 10 + (uint32_t)skyPh[i] * 22) % 300;
        if (tw > 220) continue;
        uint8_t bri = (tw < 100) ? 200 : (uint8_t)(200 - (tw - 100) * 2);
        int gx = skyX[i] / CW, gy = (skyY[i] - yStart) / CW;
        // Heat haze: a star with fire anywhere in the column below it
        // wobbles by a pixel or so. Hot air genuinely does this to
        // anything seen through it, and it costs one column scan.
        int drawX = skyX[i];
        if (gx >= 0 && gx < fw && gy >= 0 && gy < fh) {
            for (int hy = gy + 1; hy < fh; hy++) {
                if (heat[hy * MAXFW + gx] > 24) {
                    drawX += (int)(sinf((float)now / 90.0f + (float)i) * 1.6f);
                    break;
                }
            }
        }
        if (drawX < 0) drawX = 0;
        if (drawX >= w) drawX = w - 1;
        t.drawPixel(drawX, skyY[i], t.color565((uint8_t)(bri * 0.85f), (uint8_t)(bri * 0.9f), bri));
    }

    // A pale, slightly sickly moon in a top corner — a crescent via one
    // full circle then a BG-coloured circle biting a chunk out of it,
    // the same trick used elsewhere in this file for shapes without a
    // smooth-arc primitive. Drawn before the flames, so a tall tongue
    // reaching it occludes it naturally.
    {
        // Placed to dodge two different things that will eat its taps, and
        // derived rather than hardcoded so neither can silently reclaim it.
        //
        // First was the CLEAR gesture that cycles the background on the
        // right tenth of the screen. At its original w-22 the whole moon sat
        // inside that, so tapping it changed the scene out from under you.
        //
        // Second, and the reason for this second move: the ROTATE BUTTON.
        // Losing the title bar put that button in this corner as a floating
        // 55x50 target, and loop() tests it long before it ever reaches
        // backgroundTap() -- so an overlap here is not a tie, it is a loss.
        // Two changes closed the gap at once. The button grew a quarter
        // wider, taking its left edge from w-44 to w-55, and the CLEAR
        // background started drawing from row 0 instead of row 16, which
        // slid the moon 16px UP into the middle of it. At w-46 the moon's
        // whole disc sat inside the button and five taps just rotated the
        // screen five times.
        //
        // So: sit the tap circle entirely left of ROTATE_HIT_W with a few
        // pixels to spare, and hang it below the icon row rather than
        // level with it. Written off ROTATE_HIT_W so that growing the
        // button again moves the moon instead of burying it.
        const int mr = 9;
        const int mx = w - ROTATE_HIT_W - (mr + 7) - 4;   // +7 = the hit margin
        const int my = yStart + 24;                       // under the 20px icon box
        s_moonX = mx; s_moonY = my; s_moonR = mr; s_moonAt = now;

        // The crescent is a full disc with a background disc bitten out
        // of it. Sliding that bite off the edge is all "full moon"
        // takes, which makes the tap counter free to display: the moon
        // waxes as taps land, and is full while the werewolf is out.
        int bite = 5;
        if (s_wolfAt) {
            bite = 40;                                  // full
        } else if (s_moonTaps) {
            bite = 5 + (int)(s_moonTaps * 35 / MOON_TAPS_NEEDED);
        }
        t.fillCircle(mx, my, mr, (uint16_t)0xD759);
        if (bite < 2 * mr + 4) t.fillCircle(mx + bite, my - 3, mr - 1, BG);
    }

    // Where the owl ended up, so the quip bubble further down can find
    // it. -1 means the band was too short to draw a tree at all.
    int owlX = -1, owlY = -1;
    // Same idea for the werewolf: its bubble is drawn after the flames,
    // so the draw pass needs to hand its position forward. -1 means it
    // is not on stage, or is on stage but not in its speaking beat.
    int wolfSayX = -1, wolfSayY = -1;
    // 1 = the SKID line during the hold, 2 = the howl. They no longer
    // overlap: his one spoken beat and his one physical beat each get a
    // moment instead of landing on top of each other.
    int   wolfSayKind = 0;
    float wolfHowlK   = 0.0f;

    // Spooky tree, standing BEHIND the fire. Being behind is the whole
    // point: it is drawn before the flames, so they cover it a pixel at
    // a time. The previous tree was drawn last and faked that with a
    // heat test that skipped the entire tree on any frame where the fire
    // reached its base, which at 33fps is a hard on/off strobe -- a
    // flashing bar rather than a tree.
    //
    // Shape-wise it is a stack of horizontal spans whose width shrinks
    // and whose centre follows a shallow S-curve, rather than one
    // rectangle. The taper and the lean are most of what separates a
    // tree from a post.
    {
        const int   tx        = w / 6;
        const int   groundY   = yEnd - 2;
        const int   trunkTopY = yStart + bandH / 6;
        const float span      = (float)(groundY - trunkTopY);
        if (span > 24.0f) {
            // Flat, unlit bark. Tying this to litSmooth meant the whole
            // tree pulsed with the fire, which read as the tree itself
            // flickering rather than as light falling on it -- and it is
            // what made the trunk obvious enough to look like a bar in
            // the first place. A silhouette behind the fire wants to sit
            // still and stay dark.
            const uint16_t bark = (uint16_t)0x4163;

            // Trunk. leanAt is reused by the limbs and the owl so they
            // all attach to the same curve.
            for (int y = groundY; y >= trunkTopY; y--) {
                const float f = (float)(groundY - y) / span;
                int halfW = (int)(5.0f - 3.6f * f);
                if (halfW < 1) halfW = 1;
                const int cxT = tx + (int)(sinf(f * 2.4f) * 6.0f - f * 3.0f);
                t.drawFastHLine(cxT - halfW, y, halfW * 2 + 1, bark);
            }
            // Root flare, so it grows out of the ground instead of being
            // planted in it.
            t.drawFastHLine(tx - 9, groundY,     19, bark);
            t.drawFastHLine(tx - 7, groundY - 1, 15, bark);

            // Bare limbs: three segments each, thinning as they go, with
            // one fork. Alternating sides up the trunk.
            static const struct { float f; int8_t dir; float len; } LIMB[5] = {
                { 0.50f, -1, 1.00f }, { 0.63f,  1, 0.88f },
                { 0.75f, -1, 0.70f }, { 0.85f,  1, 0.60f },
                { 0.93f, -1, 0.44f }
            };
            for (uint8_t i = 0; i < 5; i++) {
                const float f = LIMB[i].f;
                const int   d = LIMB[i].dir;
                const int  by = groundY - (int)(span * f);
                const int  bx = tx + (int)(sinf(f * 2.4f) * 6.0f - f * 3.0f);
                const float L = span * 0.30f * LIMB[i].len;
                const int x1 = bx + (int)(L * 0.55f) * d, y1 = by - (int)(L * 0.34f);
                const int x2 = x1 + (int)(L * 0.42f) * d, y2 = y1 - (int)(L * 0.50f);
                const int x3 = x2 + (int)(L * 0.26f) * d, y3 = y2 - (int)(L * 0.20f);
                t.drawLine(bx, by,     x1, y1, bark);
                t.drawLine(bx, by + 1, x1, y1 + 1, bark);   // thicken at the trunk
                t.drawLine(x1, y1, x2, y2, bark);
                t.drawLine(x2, y2, x3, y3, bark);
                t.drawLine(x1, y1, x1 + (int)(L * 0.12f) * d, y1 - (int)(L * 0.55f), bark);
            }

            // Owl, on a LEFT-hand limb and high up the trunk, where the
            // flames drawn later rarely reach. Its eyes are the only
            // saturated thing in the upper band, which is what makes it
            // read at this size. The blink is deliberate and slow --
            // about 180ms every four seconds -- rather than the
            // frame-rate flicker the old tree had.
            {
                // Authored at the original 1x offsets and multiplied
                // through O, same trick as the werewolf: proportions stay
                // locked and resizing is one number. The perch offset
                // scales with him so he stays sat ON the limb rather than
                // hovering above it as he grows.
                auto O = [](int v) { return (v * 3) / 2; };

                const uint8_t LI = 2;                   // left-pointing limb
                const float f = LIMB[LI].f;
                const int  by = groundY - (int)(span * f);
                const int  bx = tx + (int)(sinf(f * 2.4f) * 6.0f - f * 3.0f);
                const float L = span * 0.30f * LIMB[LI].len;
                const int  ox = bx - (int)(L * 0.55f);  // out along it, leftward
                const int  oy = by - (int)(L * 0.34f) - O(9);
                owlX = ox; owlY = oy;

                const uint16_t owlBody = (uint16_t)0x9C6E;
                const uint16_t owlDark = (uint16_t)0x0841;

                t.fillRect(ox - O(4), oy,        O(9),  O(9), owlBody);   // body
                t.fillRect(ox - O(3), oy + O(9), O(7),  2,     owlBody);  // tail
                t.fillRect(ox - O(5), oy - O(4), O(11), O(5), owlBody);   // head
                // Ear tufts as filled wedges rather than 1px lines --
                // a hairline stayed a hairline when everything around it
                // grew, which is what made the werewolf claws look
                // spindly at 1.6x.
                t.fillRect(ox - O(5), oy - O(6), 2, O(3), owlBody);
                t.fillRect(ox - O(6), oy - O(7), 2, O(2), owlBody);
                t.fillRect(ox + O(4), oy - O(6), 2, O(3), owlBody);
                t.fillRect(ox + O(5), oy - O(7), 2, O(2), owlBody);

                if ((now % 4000) < 180) {
                    t.fillRect(ox - O(4), oy - O(1), O(3), 2, owlDark);
                    t.fillRect(ox + O(2), oy - O(1), O(3), 2, owlDark);
                } else {
                    const uint16_t eye = (uint16_t)0xFE25;
                    t.fillRect(ox - O(4), oy - O(2), O(3), O(3), eye);
                    t.fillRect(ox + O(2), oy - O(2), O(3), O(3), eye);
                    t.fillRect(ox - O(3), oy - O(1), 2, 2, owlDark);
                    t.fillRect(ox + O(3), oy - O(1), 2, 2, owlDark);
                }
                t.fillRect(ox, oy, 2, O(2), owlDark);        // beak
            }
        }
    }

    // ---- werewolf ------------------------------------------------------
    // Summoned by ten taps on the moon (see backgroundTap above). Drawn
    // here, between the tree and the flames, so fire crosses in front of
    // it exactly like the tree -- it is standing back at the treeline,
    // not in the fire.
    //
    // Every stage cross-fades. The eyes arrive first, alone in the dark,
    // and the body resolves around them a beat later; at this size two
    // saturated points read long before a silhouette does, which is the
    // same reason the owl works.
    if (s_wolfAt) {
        const uint32_t e = now - s_wolfAt;
        if (e >= WOLF_TOTAL) {
            s_wolfAt = 0;
        } else {
            float eyeF = 1.0f, bodyF = 1.0f, howl = 0.0f, coil = 0.0f;
            if (e < WOLF_EYES) {
                eyeF  = (float)e / (float)WOLF_EYES;
                bodyF = 0.0f;
            } else if (e < WOLF_EYES + WOLF_BODY) {
                bodyF = (float)(e - WOLF_EYES) / (float)WOLF_BODY;
            } else if (e >= WOLF_EYES + WOLF_BODY + WOLF_HOLD) {
                // Coil, then snap up, then hold the note. Anticipation is
                // what makes the rise read as force rather than as a
                // position change, and it costs one extra float.
                const uint32_t h = e - (WOLF_EYES + WOLF_BODY + WOLF_HOLD);
                if (h < WOLF_COIL) {
                    coil = (float)h / (float)WOLF_COIL;
                } else if (h < WOLF_COIL + WOLF_RISE) {
                    const float k = (float)(h - WOLF_COIL) / (float)WOLF_RISE;
                    coil = 1.0f - k;
                    howl = k;
                } else {
                    howl = 1.0f;
                }
            }
            // Common fade-out over the tail of the whole sequence.
            if (e > WOLF_TOTAL - WOLF_GONE) {
                const float k = 1.0f - (float)(e - (WOLF_TOTAL - WOLF_GONE)) / (float)WOLF_GONE;
                eyeF *= k; bodyF *= k;
            }

            // Front-facing, two-tone, snarling: modelled on a reference
            // sprite rather than invented. The side-on silhouette that
            // preceded this read as a wolf but not as a WEREwolf -- what
            // sells the difference is facing the viewer with a lit face,
            // red eyes and a mouthful of teeth, none of which a profile
            // can show.
            //
            // Palette is chosen around RGB332, not despite it. Red has 3
            // bits (0/36/73/109/146/182/219/255) and blue only 2
            // (0/85/170/255), so every colour below already sits on a
            // representable value and none of them drift on quantisation.
            // The body maroon is deliberately r=109 rather than 73: at 73
            // it collides with the tree bark and the two silhouettes
            // merge into one shape when they overlap.
            const uint16_t body  = blend(BG, (uint16_t)0x6920, (uint16_t)(255.0f * bodyF));
            const uint16_t pelt  = blend(BG, (uint16_t)0x4A4A, (uint16_t)(255.0f * bodyF));
            const uint16_t lit   = blend(BG, (uint16_t)0x9490, (uint16_t)(255.0f * bodyF));
            const uint16_t claw  = blend(BG, (uint16_t)0xF800, (uint16_t)(255.0f * bodyF));
            const uint16_t maw   = blend(BG, (uint16_t)0x9000, (uint16_t)(255.0f * bodyF));
            const uint16_t tooth = blend(BG, (uint16_t)0xFFFF, (uint16_t)(255.0f * bodyF));
            const uint16_t eyeR  = blend(BG, (uint16_t)0xF800, (uint16_t)(255.0f * eyeF));
            const uint16_t eyeC  = blend(BG, (uint16_t)0xFEC0, (uint16_t)(255.0f * eyeF));

            // Standing back up the slope, not on the fire's own ground
            // line: the counter rows and the densest flames both live at
            // the bottom of this band and both beat a background to the
            // pixel. Placed down there it drew correctly and was never
            // once visible. x keeps it clear of the mascot, who is drawn
            // over the background afterwards.
            const int gy = yStart + (int)((yEnd - yStart) * 0.66f);
            const int wx = (int)(w * 0.80f);
            const int breathe = (int)(sinf((float)now / 520.0f) * 1.0f);
            // Head goes back three times as far as it used to, and the
            // coil pulls it DOWN first. rise lifts the whole animal --
            // legs and neck stretch rather than the drawing translating.
            const int lift = (int)(howl * 14.0f) - (int)(coil * 5.0f);
            const int rise = (int)(howl * 6.0f)  - (int)(coil * 4.0f);

            // Everything below is authored at the original 1x offsets
            // and multiplied through Z, so the proportions stay locked
            // and resizing the creature is one number rather than forty.
            // At 1.6x the silhouette runs about 67px wide and 76 tall,
            // which still clears the mascot on the left (he ends around
            // x=208) and the right edge of a 320px panel.
            auto Z = [](int v) { return (v * 8) / 5; };

            const int cx  = wx;
            const int bob = breathe;
            const int hy  = gy - Z(48) + bob - lift - rise;   // top of the skull

            // Speaks from the moment the body has fully resolved right
            // through the howl, so the line is up while it rears back
            // and throws its head -- the animation is the delivery. Only
            // the fades are excluded, where the text would still be
            // perfectly legible while the speaker was not.
            // The line lands during the hold and is gone before he moves;
            // the howl then has the stage. Previously the SKID text was up
            // through the whole howl, so neither beat read.
            if (e >= WOLF_EYES + WOLF_BODY &&
                e <  WOLF_EYES + WOLF_BODY + WOLF_HOLD) {
                wolfSayX = cx;
                wolfSayY = hy - Z(15);
                wolfSayKind = 1;
            } else if (howl > 0.25f) {
                wolfSayX = cx;
                wolfSayY = hy - Z(20);
                wolfSayKind = 2;
                wolfHowlK = (howl - 0.25f) / 0.75f;
            }

            if (bodyF > 0.02f) {
                // Legs, planted wide, and heavy dark feet.
                // Legs stretch as he rears rather than sliding upward, so
                // his feet stay planted where they were.
                t.fillRect(cx - Z(10), gy - Z(19) - rise, Z(7),  Z(16) + rise, body);
                t.fillRect(cx + Z(4),  gy - Z(19) - rise, Z(7),  Z(16) + rise, body);
                t.fillRect(cx - Z(13), gy - Z(4),  Z(11), Z(4),  pelt);
                t.fillRect(cx + Z(3),  gy - Z(4),  Z(11), Z(4),  pelt);

                // Torso with a lighter chest panel -- the two-tone is
                // most of what stops this reading as one dark blob.
                t.fillRect(cx - Z(11), gy - Z(35) + bob - rise, Z(23), Z(17), body);
                t.fillRect(cx - Z(5),  gy - Z(34) + bob - rise, Z(11), Z(14), pelt);

                // Hunched shoulders, wider than the chest.
                t.fillRect(cx - Z(15), gy - Z(39) + bob - rise, Z(31), Z(6), body);

                // Arms swing from a fixed shoulder instead of standing as
                // two frozen rectangles. There is no rotation on this
                // display, but drawWideLine takes arbitrary endpoints and
                // costs the same as the fillRect it replaces -- so the
                // coil pulls them in and the note throws them wide, and
                // the hands and claws simply follow wherever the arm ends.
                const int shy = gy - Z(37) + bob - rise;
                const int ahL = cx - Z(17) + (int)(coil * Z(6)) - (int)(howl * Z(9));
                const int ahR = cx + Z(17) - (int)(coil * Z(6)) + (int)(howl * Z(9));
                const int ahy = gy - Z(18) + bob - rise
                                - (int)(coil * Z(4)) - (int)(howl * Z(7));
                t.drawWideLine(cx - Z(16), shy, ahL, ahy, Z(6), body);
                t.drawWideLine(cx + Z(16), shy, ahR, ahy, Z(6), body);
                t.fillRect(ahL - Z(4), ahy - Z(2), Z(8), Z(5), pelt);
                t.fillRect(ahR - Z(4), ahy - Z(2), Z(8), Z(5), pelt);
                for (int k = 0; k < 3; k++) {
                    t.fillRect(ahL - Z(4) + k * Z(3), ahy + Z(3), Z(2), Z(4), claw);
                    t.fillRect(ahR - Z(4) + k * Z(3), ahy + Z(3), Z(2), Z(4), claw);
                }

                // Neck, sized from lift so the head stays attached when
                // it goes back for the howl.
                t.fillRect(cx - Z(5), hy + Z(11), Z(11), Z(8) + lift, body);

                // Skull, with a lighter muzzle mask over it.
                t.fillRect(cx - Z(10), hy,        Z(21), Z(13), pelt);
                t.fillRect(cx - Z(5),  hy + Z(4), Z(11), Z(10), lit);

                // Ears taper to a point over three steps and stand well
                // proud of the crest. An earlier version had ears and
                // crest tufts at the same height and even spacing, which
                // turned the whole skull into a crown.
                t.fillRect(cx - Z(11), hy - Z(4), Z(4), Z(4), pelt);
                t.fillRect(cx - Z(10), hy - Z(7), Z(3), Z(3), pelt);
                t.fillRect(cx - Z(9),  hy - Z(9), Z(2), Z(2), pelt);
                t.fillRect(cx + Z(8),  hy - Z(4), Z(4), Z(4), pelt);
                t.fillRect(cx + Z(8),  hy - Z(7), Z(3), Z(3), pelt);
                t.fillRect(cx + Z(8),  hy - Z(9), Z(2), Z(2), pelt);
                // Ragged crest: short, uneven, and well below the ears.
                t.fillRect(cx - Z(5), hy - Z(2), Z(2), Z(2), pelt);
                t.fillRect(cx - Z(1), hy - Z(3), Z(2), Z(3), pelt);
                t.fillRect(cx + Z(3), hy - Z(2), Z(2), Z(2), pelt);

                // Nose, then the open snarl. The howl drops the jaw
                // further and the teeth go with it.
                const int jaw = (int)(howl * 5.0f) * 8 / 5;
                t.fillRect(cx - Z(2), hy + Z(6),  Z(4),  Z(3), pelt);
                t.fillRect(cx - Z(5), hy + Z(10), Z(11), Z(4) + jaw, maw);
                t.fillRect(cx - Z(5), hy + Z(10), Z(11), Z(1) + 1, tooth);
                t.fillRect(cx - Z(5), hy + Z(13) + jaw, Z(11), Z(1) + 1, tooth);
            }

            // Eyes last so nothing paints over them: red, angled inward
            // along the top edge, with a hot centre. A plain rectangle
            // pair read as goggles. These arrive before the body does
            // and are the whole of the first beat.
            t.fillRect(cx - Z(8), hy + Z(5), Z(6), Z(3), eyeR);
            t.fillRect(cx + Z(3), hy + Z(5), Z(6), Z(3), eyeR);
            t.fillRect(cx - Z(5), hy + Z(4), Z(3), Z(1) + 1, eyeR);
            t.fillRect(cx + Z(3), hy + Z(4), Z(3), Z(1) + 1, eyeR);
            if (howl > 0.55f) {
                t.fillRect(cx - Z(7), hy + Z(6), Z(4), Z(1) + 1, eyeC);
                t.fillRect(cx + Z(4), hy + Z(6), Z(4), Z(1) + 1, eyeC);
            } else {
                t.fillRect(cx - Z(6), hy + Z(6), Z(2), Z(2), eyeC);
                t.fillRect(cx + Z(5), hy + Z(6), Z(2), Z(2), eyeC);
            }

            // The note itself, as three rings rolling off the muzzle.
            // TFT_eSPI has no arc primitive and a full drawCircle centred
            // here would run straight down through his own body, so each
            // ring is a short run of line segments over a limited angle.
            // Twelve a ring is enough that the joins do not read at this
            // radius, and 36 drawLine calls on an 8-second easter egg is
            // not a number worth optimising.
            if (howl > 0.05f) {
                const int mx = cx, my = hy + Z(9);
                for (int r = 0; r < 3; r++) {
                    float k = howl * 1.6f + (float)r * 0.33f;
                    k -= (float)(int)k;                    // wrap to 0..1
                    const int rad = Z(10) + (int)(k * Z(34));
                    // Full strength at the near edge: these have to read
                    // against flame, which is the brightest thing in the
                    // scene, so anything dimmer than this is simply lost.
                    const uint16_t ring = blend(BG, (uint16_t)0xFEC0,
                                                (uint16_t)(255.0f * (1.0f - k * 0.75f) * bodyF));
                    int px = 0, py = 0;
                    for (int i = 0; i <= 12; i++) {
                        // -145 deg to -35 deg: up and outward, never down
                        const float a = -2.53f + (float)i * (1.92f / 12.0f);
                        const int qx = mx + (int)(cosf(a) * (float)rad);
                        const int qy = my + (int)(sinf(a) * (float)rad);
                        if (i) t.drawLine(px, py, qx, qy, ring);
                        px = qx; py = qy;
                    }
                }
            }
        }
    }

    // Draw the flames over the sky and tree above, coalescing runs of
    // identical colour into one fillRect. Cold cells are SKIPPED
    // rather than painted with BG, which is what lets anything sit
    // behind the fire at all: the band is cleared once further up and
    // the flames paint over whatever was drawn into it. The old loop
    // painted every cell, so nothing could ever be behind it -- the
    // tree had to be drawn last and fake occlusion with a per-frame
    // heat test, which strobed. Draw order does that job correctly
    // and for free.
    for (int y = 0; y < fh; y++) {
        const uint8_t* row = &heat[y * MAXFW];
        int      runStart = -1;              // -1 == no run open
        uint16_t runCol   = 0;
        for (int x = 0; x < fw; x++) {
            uint8_t v = row[x];
            if (v > HEAT_MAX) v = HEAT_MAX;
            if (v == 0) {                    // cold: leave whatever is behind
                if (runStart >= 0) {
                    t.fillRect(runStart * CW, yStart + y * CW,
                               (x - runStart) * CW, CW, runCol);
                    runStart = -1;
                }
                continue;
            }
            // Dither along the heat ramp rather than in RGB. The flame
            // body below heat 36 is pure red, so an RGB dither can only
            // ever ADD green and blue that do not belong: in RGB332
            // those are 3- and 2-bit channels, so the offsets crossed
            // whole levels and turned dark red into olive-brown. Nudging
            // the heat index keeps every cell on the calibrated ramp,
            // breaks banding the same, and costs an add rather than
            // three float clamps and a colour conversion.
            int vd = (int)v + (FIRE_BAYER[(x & 3) | ((y & 3) << 2)] >> 2);
            if (vd < 1)        vd = 1;       // never dither a lit cell dark
            if (vd > HEAT_MAX) vd = HEAT_MAX;
            uint16_t col = fireLUT[vd];
            if (runStart < 0) { runStart = x; runCol = col; continue; }
            if (col != runCol) {
                t.fillRect(runStart * CW, yStart + y * CW,
                           (x - runStart) * CW, CW, runCol);
                runStart = x;
                runCol   = col;
            }
        }
        if (runStart >= 0) {
            t.fillRect(runStart * CW, yStart + y * CW,
                       (fw - runStart) * CW, CW, runCol);
        }
    }

    // The werewolf has exactly one thing to say. Right-aligned to the
    // screen rather than centred on the wolf: the line is wide, the wolf
    // stands at 80% across, and centring it would run the left end back
    // under the mascot -- who is drawn over this background by ui_clear
    // and would clip the first few letters off mid-word.
    // Embers: a handful of sparks pop free of the flame and drift
    // upward, cooling from bright yellow through orange to nothing —
    // sells the "fire" far more than the heat grid alone. They spawn
    // at a randomly chosen flame source rather than anywhere across
    // the width, which is what the old version did: an ember could pop
    // out of bare ground where there was no flame at all.
    using bgst_fire::NE;
    auto& ex = bgS.ex; auto& ey = bgS.ey; auto& evy = bgS.evy;
    auto& emberInited = bgS.emberInited;
    if (!emberInited) {
        for (uint8_t i = 0; i < NE; i++) { ex[i] = -1; ey[i] = -1; evy[i] = 0; }
        emberInited = true;
    }
    for (uint8_t i = 0; i < NE; i++) {
        if (ey[i] < (float)yStart) {
            if (s_animK > 0.0f && random(0, 30) == 0) {
                uint8_t si = (uint8_t)random(0, NSRC);
                ex[i]  = srcX[si] * (float)CW + (float)random(-6, 7);
                if (ex[i] < 0.0f) ex[i] = 0.0f;
                if (ex[i] > (float)(w - 1)) ex[i] = (float)(w - 1);
                ey[i]  = (float)(yEnd - 6);
                evy[i] = 0.6f + (float)random(0, 100) / 100.0f * 0.8f;
            }
            continue;
        }
        ey[i] -= evy[i] * s_animK;
        // Embers are light enough that the wind moves them noticeably
        // more than it bends the flame body.
        ex[i] += (windF * 0.85f + sinf((float)now / 260.0f + i) * 0.4f) * s_animK;
        if (ex[i] < 0.0f || ex[i] > (float)(w - 1)) { ey[i] = (float)(yStart - 1); continue; }
        float lifeFrac = (ey[i] - (float)yStart) / (float)bandH;
        if (lifeFrac < 0.0f) lifeFrac = 0.0f;
        uint16_t emberCol = (lifeFrac > 0.6f)
            ? (uint16_t)0xFEEA
            : blend(BG, (uint16_t)0xFBC2, (uint16_t)(255 * (lifeFrac / 0.6f)));
        t.drawPixel((int)ex[i], (int)ey[i], emberCol);
    }
#endif
}

// ---- SNOWFALL -------------------------------------------------------
// A night ski hill with a moon over it, riders on skis and boards coming
// down it, and a yeti who is usually not quite fast enough.
//
// PARALLAX. Three planes, and the rule that makes them work is that
// speed, SIZE and HEIGHT all move together. The version before this gave
// every tree the same height and the same ground line but a random
// speed, which is exactly what reads as out of sync -- identical objects
// at identical distance cannot be travelling at different rates. Here a
// slower tree is also smaller and also sits higher up the screen, which
// is what depth actually looks like.
//
// Trees are 2.1x the skier on his own plane. They were the same height
// as him before, which made him a giant.
//
// Everything that stands on the ground stands on s_bgFloor, not yEnd --
// the trap the Gibson calls the Mowin' Man bug.
static const uint8_t SNOW_COLS = 40;
static const uint8_t SNOW_N    = 56;
static const uint8_t TREE_FAR  = 6;
static const uint8_t TREE_ACT  = 5;
static const uint8_t PROP_N    = 4;      // rocks, stumps and jump ramps
static const uint8_t SNOW_MAXD = 24;
static const int     SNOW_RISE = 26;

// One world speed; every plane is a multiple of it. Changing the feel of
// the whole hill is this number and nothing else.
static const float   WORLD_SPD = 0.34f;
static const float   PL_FAR    = 0.22f;
static const float   PL_ACT    = 1.00f;
static const float   PL_NEAR   = 2.40f;

struct SnowFlake { float x, y; uint8_t layer, ph; };
struct SnowObj   { float x; uint8_t a, b; };      // a: height/kind, b: spare

// The flakes take turns in the background arena (see bgState), and the init
// flag with them: when it starts over, drawSnowfall() lays the whole hill out
// again, trees, riders and all. The rest stays plain statics -- small, and
// read by the helpers and the knock tests.

// ---- scene slice: SNOWFALL ------------------------------------------
namespace bgst_snow {
struct State {
    SnowFlake s_flk[SNOW_N] = {};
    bool      s_snowInit = false;
    float     acc = 0.0f;                         // the bank's settle timer
};
}  // namespace bgst_snow
static SnowObj   s_far[TREE_FAR];
static SnowObj   s_act[TREE_ACT];
static SnowObj   s_prop[PROP_N];                  // kind in .b: 0 rock 1 stump 2 jump
// The active trees carry a snow load in .b: 0..255, built up during a
// squall and shed in one dump when it gets too heavy. Loading them one
// at a time rather than all together is the whole point -- a hillside
// where every tree whitens on the same frame reads as a palette swap.
static float     s_lodgeX = 0.0f;                 // the lodge, on the far plane
static float     s_nearX = 0.0f;                  // one foreground tree
static float     s_iglooX = 0.0f;                 // the igloo, now and then on the slope
static uint8_t   s_bankD[SNOW_COLS];
static uint8_t   s_trackD[SNOW_COLS];             // carved tracks, fill back in

static float    s_wxInten = 0.18f, s_wxTarget = 0.35f, s_wxWind = 0.0f;
static uint32_t s_wxNextAt = 0, s_snLastMs = 0;

// Dawn runs on its own long clock -- minutes, not seconds. It warms the
// sky, melts the bank faster and keeps the yeti off the hill.
static const uint32_t DAWN_CYCLE = 210000;
static uint32_t s_dawnAt = 0;

// ---- skier -----------------------------------------------------------
// Three riders on the hill instead of one, each on its own timer and
// each on either skis or a board. One rider meant the slope stood empty
// most of the time and the yeti had nothing to chase whenever he felt
// like turning up, so he sat waiting on a target that was not there.
static const uint8_t RIDER_N = 3;
struct Rider {
    float    x, air, vy;
    uint32_t next;
    uint32_t crashAt;   // 0 = upright; otherwise when he went down
    const char* say;    // his own bubble, independent of the chase
    uint32_t sayTil;
    uint8_t  trick;
    uint8_t  kind;      // 0 skis, 1 board
    uint8_t  var;       // which outfit
    bool     live;
};
// What he says once the snow has settled. Short, and none of them a
// complaint that lasts longer than the crash did.
static const char* const CRASH_SAY[8] = {
    "oof", "ow.", "*crunch*", "I'm fine", "worth it", "my skis",
    "send it", "did you see" };
// How long he is down for. TUMBLE is gear still leaving, then he lies
// there, and the bubble only appears once he has stopped moving --
// a speech bubble over a body still cartwheeling is a caption, not a
// reaction.
static const uint32_t CRASH_TUMBLE = 420;
static const uint32_t CRASH_HOLD   = 1500;
static Rider  s_rid[RIDER_N];
static int8_t s_chaseTgt = -1;     // the rider the yeti has picked, or -1

// ---- the chase -------------------------------------------------------
// The outcome is rolled ONCE when he sets off, and his speed follows
// from it -- a yeti who is going to lose is visibly slower the whole way
// rather than teleporting to a decision at the last moment.
enum class ChaseEnd : uint8_t { GIVEUP, WINDED, TRIP, BEATEN, EAT };
enum class ChaseSt  : uint8_t { NONE, RUN, RESOLVE, LEAVE };
static ChaseSt  s_cSt  = ChaseSt::NONE;
static ChaseEnd s_cEnd = ChaseEnd::GIVEUP;
static uint32_t s_cAt = 0, s_cNext = 0;
// When the eat sequence itself began. Separate from s_cAt because that
// one is reset by every state change, and the EAT pose outlives its
// state: the draw keeps posing him for 400ms after RESOLVE hands over to
// LEAVE. Timed against s_cAt, the sequence restarted from frame zero at
// that hand-over -- the swallowed rider reappeared in his hands and his
// gut deflated, then both vanished when the pose expired.
static uint32_t s_eatAt = 0;
static float    s_yX = -60.0f;

// Wildlife. The dog trots the hill and breaks into a run alongside the
// skier when he passes; the hare bolts flat out the moment the yeti is
// anywhere on screen; birds burst off a tree when a jump goes off next
// to it. All three exist to make the hill feel occupied between chases.
static float    s_dogX = -60.0f, s_hareX = -60.0f;
static uint32_t s_birdAt = 0;
static float    s_birdX = 0.0f, s_birdY = 0.0f;

enum class YPose : uint8_t { RUN, EAT, WINDED, DOWN, RECOIL };

// ---- chase chatter ---------------------------------------------------
// They talk while it happens. Short lines only: the bubble uses the 6px
// font over a busy hill, and much past fourteen characters it stops
// being readable at a glance, which is the only glance it gets.
static const char* const SKI_TAUNT[6] = {
    "can't catch me", "too slow!", "nice legs", "later, furball",
    "eat my powder", "still hungry?" };
static const char* const YETI_TAUNT[6] = {
    "GRAAAH", "COME HERE", "MINE", "RRRAAA", "HUNGRY", "STOP RUNNING" };
static const char* const SAY_GIVEUP[2] = { "worth a try", "...fine" };
static const char* const SAY_WINDED[2] = { "*wheeze*", "one sec" };
static const char* const SAY_BEATEN[2] = { "BONK", "not today" };
// The eat talks in two beats now, because it has two beats. The first
// pair lands while he is holding the rider up and looking at him, and
// the second when he decides. Kept short: the bubble is 6px type over a
// busy hill and gets one glance.
static const char* const EAT_LOOK_Y[4] = {
    "hm.", "let me see", "checks out", "no lift pass" };
static const char* const EAT_LOOK_S[4] = {
    "hi.", "sir?", "I'm mostly bone", "we can talk" };
static const char* const EAT_BITE_Y[4] = {
    "yep", "five stars", "mm", "worth the run" };
static const char* const EAT_BITE_S[4] = {
    "oh COME on", "not the face", "tell my dog", "bye" };

static const char* s_saySkiTxt = nullptr;
static const char* s_sayYetTxt = nullptr;
static uint32_t    s_saySkiTil = 0, s_sayYetTil = 0, s_sayNextAt = 0;

// A small speech bubble with a tail, above whoever said it. Same paper
// and ink the werewolf uses on FIRE, at half the size.
static void snowSay(TFT_eSPI& t, int x, int topY, const char* txt) {
    if (!txt) return;
    // The pets' face, as the fire owl's: unchanged on the small boards
    // (11 high at the 6x8 font), bigger on the large ones, and FONTS > PETS
    // moves it.
    const uint8_t callerFont = t.textfont;
    petFontOn(t);
    while (t.textWidth(txt) + 6 > t.width() - 2 && petFontSmaller(t)) {}
    const int bw = t.textWidth(txt) + 6, bh = t.fontHeight() + 3;
    int bx = x - bw / 2;
    if (bx < 1) bx = 1;
    if (bx + bw > t.width() - 1) bx = t.width() - 1 - bw;
    const int by = topY - bh - 4;
    const uint16_t paper = (uint16_t)0xF77C, ink = (uint16_t)0x1061;
    t.fillRect(bx, by, bw, bh, paper);
    t.drawRect(bx, by, bw, bh, ink);
    int tx = x - 2;
    if (tx < bx + 2) tx = bx + 2;
    if (tx > bx + bw - 5) tx = bx + bw - 5;
    t.fillRect(tx, by + bh, 3, 2, paper);
    t.fillRect(tx, by + bh + 2, 1, 2, paper);
    t.setTextColor(ink, paper);
    t.setCursor(bx + 3, by + 2);
    t.print(txt);
    t.setTextFont(callerFont);
    t.setTextSize(1);
}

// THE EAT. The payoff, and it runs about one chase in six, so it has to
// be worth having waited for.
//
// It used to be grab-lift-chomp: the yeti being fast. It is an
// INSPECTION now -- he catches the rider, raises him to eye level, holds
// him there and looks at him, turns him over to check the other side,
// and only then eats him. The pause in the middle is the whole joke, and
// a pause was the one thing the old version had none of.
//
// It also reads better at this size for an unglamorous reason: a held
// pose gives the eye time to work out what it is looking at, where a
// fast one is over before it has been parsed.
static const uint32_t EAT_GRAB  = 300;    // hoisted off his skis, kicking
static const uint32_t EAT_RAISE = 760;    // lifted to eye level
static const uint32_t EAT_LOOK  = 1320;   // held there. nothing moves.
static const uint32_t EAT_TURN  = 1720;   // rotated over to head-first
static const uint32_t EAT_CHOMP = 2140;   // in, and the jaw closes
static const uint32_t EAT_GULP  = 2440;   // gone; the gut swells
static const uint32_t EAT_PAT   = 2980;   // satisfied
static const uint32_t EAT_TOTAL = EAT_PAT;

// The victim, drawn in front of the yeti. There is no rotation on this
// display, so "turning him over" is three discrete orientations --
// upright, tilted, horizontal -- which is the same lookup-table answer
// every rotating thing in this project has had to use.
static void snowVictim(TFT_eSPI& t, int x, int y, uint32_t age, uint32_t now,
                       uint8_t kind, uint8_t var) {
    if (age >= EAT_CHOMP) return;          // nothing left to show
    const uint16_t skin = (uint16_t)0xF611, boot = (uint16_t)0x2146;
    uint16_t coat = (uint16_t)0x2A7A, coatL = (uint16_t)0x7D1F;
    uint16_t pant = (uint16_t)0x2D83, hat = (uint16_t)0xE101;
    uint16_t gear = (uint16_t)0xFE83;
    if (kind) {                            // a boarder: different kit
        coat = (uint16_t)0x91FA; coatL = (uint16_t)0xC47F;
        pant = (uint16_t)0x2146;   hat  = (uint16_t)0xFE83;
        gear = (uint16_t)0xFB02;
    }
    if (var == 1) { coat = (uint16_t)0xE163; coatL = (uint16_t)0xFC6D;
                    pant = (uint16_t)0x1905; hat = (uint16_t)0xFE83; }
    else if (var == 2) { coat = (uint16_t)0xEF7E; coatL = WHITE;
                         pant = (uint16_t)0x91FA; hat = (uint16_t)0x2D83; }

    const int B = y - (int)(sinf((float)now / 90.0f) * 1.5f);
    // How hard he is struggling. Frantic on the way up, then almost
    // nothing while he is being looked at -- he has worked out how this
    // ends, and stillness there is what sells the beat.
    float fight = 1.0f;
    if (age >= EAT_RAISE && age < EAT_TURN) fight = 0.18f;
    else if (age >= EAT_TURN) fight = 0.55f;
    const int kick = (int)(sinf((float)now / 55.0f) * 3.0f * fight);
    const int wav  = (int)(sinf((float)now / 70.0f) * 3.0f * fight);

    if (age < EAT_TURN) {
        // ---- upright: caught, lifted, then held out to be looked at --
        int vx, vy;
        if (age < EAT_GRAB) { vx = x + 15; vy = B - 26; }
        else if (age < EAT_RAISE) {
            const float k = (float)(age - EAT_GRAB) / (float)(EAT_RAISE - EAT_GRAB);
            vx = x + 15 + (int)(k * 6.0f);
            vy = B - 26 - (int)(k * 22.0f);
        } else { vx = x + 21; vy = B - 48; }
        t.fillRect(vx - 5, vy + 12, 4, 8 + kick, pant);     // legs, dangling
        t.fillRect(vx + 1, vy + 12, 4, 8 - kick, pant);
        t.fillRect(vx - 6, vy + 19 + kick, 5, 3, boot);
        t.fillRect(vx + 1, vy + 19 - kick, 5, 3, boot);
        t.fillRect(vx - 6, vy, 12, 13, coat);
        t.fillRect(vx - 6, vy, 12, 3, coatL);
        t.fillRect(vx - 10, vy + 2 - wav, 5, 6, coat);      // arms
        t.fillRect(vx + 6,  vy + 2 + wav, 5, 6, coat);
        t.fillRect(vx - 3, vy - 7, 8, 7, skin);
        // Eyes: wide on the way up, then flat resignation while he is
        // being inspected. Two pixels of difference and it does the work.
        if (age < EAT_RAISE) {
            t.fillRect(vx - 2, vy - 5, 2, 3, (uint16_t)0x3943);
            t.fillRect(vx + 2, vy - 5, 2, 3, (uint16_t)0x3943);
        } else {
            t.fillRect(vx - 2, vy - 4, 2, 1, (uint16_t)0x3943);
            t.fillRect(vx + 2, vy - 4, 2, 1, (uint16_t)0x3943);
        }
        t.fillRect(vx - 4, vy - 11, 10, 4, hat);
        return;
    }

    // ---- turning over, then head first ------------------------------
    // Two frames of tilt between upright and horizontal. Three
    // orientations is the fewest that reads as a rotation rather than
    // as a cut, which is exactly what two of them looked like.
    const float k = (float)(age - EAT_TURN) / (float)(EAT_CHOMP - EAT_TURN);
    if (k < 0.34f) {
        const int vx = x + 19, vy = B - 46;
        t.fillRect(vx - 8, vy + 4, 13, 9, coat);            // body on the diagonal
        t.fillRect(vx - 8, vy + 4, 13, 3, coatL);
        t.fillRect(vx + 4, vy + 9, 9, 7, pant);
        t.fillRect(vx - 14, vy - 1, 8, 7, skin);            // head dropping
        t.fillRect(vx - 17, vy - 3, 5, 6, hat);
        t.fillRect(vx + 11, vy + 14 + kick, 5, 3, boot);
        t.fillRect(vx - 5, vy + 12 + wav, 5, 5, coat);
        if (kind) t.fillRect(vx + 13, vy + 12, 14, 3, gear);
        else { t.fillRect(vx + 13, vy + 11, 11, 2, gear);
               t.fillRect(vx + 13, vy + 16, 11, 2, gear); }
        return;
    }
    // Horizontal, head first at the teeth, sliding in as the jaw works.
    const int adv = (int)((k - 0.34f) / 0.66f * 11.0f);
    const int hx = x + 4 - adv, hy = B - 42;
    t.fillRect(hx + 2, hy, 6, 5, hat);                      // cap, at the teeth
    t.fillRect(hx + 7, hy + 2, 5, 5, skin);
    t.fillRect(hx + 10, hy + 5, 11, 8, coat);
    t.fillRect(hx + 10, hy + 5, 11, 2, coatL);
    t.fillRect(hx + 12, hy + 3, 5, 4, coat);
    t.fillRect(hx + 19, hy + 10, 9, 7, pant);
    t.fillRect(hx + 25, hy + 15 + kick, 5, 4, boot);
    t.fillRect(hx + 25, hy + 20 - kick, 5, 4, boot);
    if (kind) t.fillRect(hx + 27, hy + 16, 15, 3, gear);    // one plank
    else { t.fillRect(hx + 27, hy + 13 + kick, 11, 2, gear);
           t.fillRect(hx + 27, hy + 21 - kick, 11, 2, gear); }
}

// ---- sprites ---------------------------------------------------------

// An aurora, drawn as undulating horizontal ribbons rather than as
// vertical curtains. Two reasons, and the second is the real one.
//
// Cheapness: a ribbon is one drawFastHLine per row, where a curtain is
// several fillRects per COLUMN -- about 70 calls against 200 for the
// same band of sky.
//
// And the palette. This is the one large soft thing this display can
// actually render, because green has EIGHT levels where blue has four.
// Every other atmospheric effect on this hill has had to be fought
// through a four-step blue ramp; an aurora is mostly green with a warm
// base, so the falloff gets eight steps in the channel doing the work
// and the ordered dither only has to cover the gaps between them.
static void snowAurora(TFT_eSPI& t, int w, int yStart, int bandH,
                       uint32_t now, float strength, uint16_t skyTop, uint16_t skyLow) {
    if (strength <= 0.02f) return;
    const int top = yStart + 3;
    const int hgt = (bandH * 32) / 100;
    if (hgt < 10) return;
    static const int8_t ADITH[4] = { -7, 3, 7, -3 };
    for (uint8_t rb = 0; rb < 2; rb++) {
        const float ph = (float)now / (2600.0f + rb * 900.0f) + rb * 2.3f;
        const int   th = hgt - rb * (hgt / 4);
        // Top of this ribbon, not its centre. Centring it put half of the
        // first ribbon above yStart, where every row was thrown away by
        // the clamp below -- so the brightest part of the aurora, which
        // is its middle, was the part being clipped off.
        const int   cy = top + rb * (hgt / 5);
        for (int r = 0; r < th; r++) {
            const int y = cy + r;
            if (y < yStart + 1 || y >= yStart + bandH) continue;
            // The ribbon snakes sideways as it descends, which is what
            // makes it read as a sheet rather than as a stack of bars.
            const float sway = sinf((float)r * 0.16f + ph) * 44.0f
                             + sinf((float)r * 0.07f - ph * 0.7f) * 30.0f;
            const int cx = w / 2 + (int)sway;
            const int half = 52 + (int)(sinf((float)r * 0.11f + ph * 1.4f) * 26.0f);
            int x0 = cx - half, x1 = cx + half;
            if (x0 < 0) x0 = 0;
            if (x1 > w) x1 = w;
            if (x1 - x0 < 2) continue;
            // Brightest through the middle of the ribbon, dying at both
            // edges, plus the row dither so the boundary is not a line.
            float f = 1.0f - fabsf((float)r - th * 0.5f) / (th * 0.5f);
            f = f * f;
            int a = (int)(f * strength * 190.0f) + ADITH[y & 3];
            if (a <= 3) continue;
            if (a > 255) a = 255;
            // Green through the body, warming to red at the bottom edge
            // where a real one goes pink. Blue is left near the sky's own
            // value throughout: four levels cannot ramp, and trying makes
            // a band.
            const float low = (float)r / (float)th;
            const uint16_t hue = t.color565((uint8_t)(40 + low * 190.0f),
                                            (uint8_t)(255 - low * 60.0f),
                                            (uint8_t)(120 - low * 60.0f));
            const uint16_t sky = blend(skyTop, skyLow,
                                       (uint16_t)((y - yStart) * 255 / (bandH > 0 ? bandH : 1)));
            t.drawFastHLine(x0, y, x1 - x0, blend(sky, hue, (uint16_t)a));
        }
    }
}

// The igloo on the slope, 24 wide and 13 tall, its base on the snow at
// (x, gy). Snow blocks, a dark door, and -- until MEATY is earned -- two
// eyes in the door that blink and open wider with each knock.
static void snowIgloo(TFT_eSPI& t, int x, int gy, uint32_t now, uint16_t lit, uint16_t dim) {
    const int R = 12, Hh = 13;
    const uint16_t edge = blend(dim, (uint16_t)0x4A69, 110);
    for (int i = 0; i < Hh; i++) {
        const int d = Hh - i;
        int hw = 0;
        while ((hw + 1) * (hw + 1) * Hh * Hh <= R * R * (Hh * Hh - d * d + d)) hw++;
        t.drawFastHLine(x - hw - 1, gy - Hh + i, 2 * hw + 2, edge);
        if (hw > 0) t.drawFastHLine(x - hw, gy - Hh + i, 2 * hw, lit);
    }
    t.drawFastHLine(x - 3, gy - Hh - 1, 6, edge);
    // block lines
    for (int y = gy - 4, row = 0; y > gy - Hh + 2; y -= 4, row++) {
        const int d = gy - y;
        int hw = 0;
        while ((hw + 1) * (hw + 1) * Hh * Hh <= R * R * (Hh * Hh - d * d)) hw++;
        if (hw > 2) t.drawFastHLine(x - hw + 1, y, 2 * hw - 2, dim);
        for (int bx = x - hw + 3 + (row & 1) * 3; bx < x + hw - 1; bx += 6) t.drawFastVLine(bx, y - 3, 3, dim);
    }
    // the door, a little left of centre
    const int dx = x - 3;
    t.fillRect(dx - 4, gy - 6, 9, 6, (uint16_t)0x18A2);
    t.drawFastHLine(dx - 3, gy - 7, 7, (uint16_t)0x18A2); t.drawFastHLine(dx - 2, gy - 8, 5, (uint16_t)0x18A2);
    if (Potsy::meatyUnlocked()) return;              // he lives with you now
    // two eyes in the dark, blinking; wider with every knock
    const bool blink = (now % 3700u) < 160;
    const int open = s_iglooKnocks;                      // 0, 1 or 2
    for (int e = 0; e < 2; e++) {
        const int ex = dx - 3 + e * 4, ey = gy - 5 - (open ? 1 : 0);
        if (blink && !open) { t.drawFastHLine(ex, ey + 1, 3, (uint16_t)0xFFFF); continue; }
        // half shut until knocked; wide open, pupils up, after one
        t.fillRect(ex, ey, 3, open ? 3 : 2, (uint16_t)0xFFFF);
        t.drawPixel(ex + 1, ey + (open ? 0 : 1), (uint16_t)0x0000);
    }
}

// The lodge on the far ridge. Every window runs its own slow brightness
// cycle off a hash of its index, so they drift out of step: one dims
// while another comes up, one flickers like there is a fire in it, and
// now and then one goes out completely for a while and comes back. A row
// of windows all at one brightness reads as a decal; the same row
// varying independently reads as a building with people in it.
static void snowLodge(TFT_eSPI& t, int x, int ridgeY, uint32_t now,
                      float dawn, uint16_t haze) {
    const uint16_t beam  = blend((uint16_t)0x51C5, haze, 60);
    const uint16_t beamD = blend((uint16_t)0x3123, haze, 60);
    const uint16_t roof  = blend((uint16_t)0xEF9F, haze, 40);
    const uint16_t roofE = blend((uint16_t)0xB5F9, haze, 40);
    const uint16_t frame = blend((uint16_t)0x28E3, haze, 50);
    // Night is when the windows matter; they wash out as the sun comes up.
    const float lit = 1.0f - dawn * 0.85f;

    // Body: two storeys, with the upper one set back a little so the
    // roofline has a step in it instead of being one long wedge.
    t.fillRect(x - 17, ridgeY - 13, 34, 13, beam);
    t.fillRect(x - 17, ridgeY - 13, 34, 1,  beamD);
    t.fillRect(x - 12, ridgeY - 22, 24, 9,  beam);
    // Horizontal log courses -- three lines is enough to say timber.
    for (uint8_t i = 0; i < 3; i++) t.fillRect(x - 17, ridgeY - 10 + i * 4, 34, 1, beamD);
    // Roofs, snow-loaded, with an overhang and a shaded eave under it.
    t.fillRect(x - 20, ridgeY - 17, 40, 4, roof);
    t.fillRect(x - 20, ridgeY - 18, 40, 2, blend(roof, WHITE, 120));
    t.fillRect(x - 20, ridgeY - 13, 40, 1, roofE);
    t.fillRect(x - 15, ridgeY - 26, 30, 4, roof);
    t.fillRect(x - 15, ridgeY - 27, 30, 2, blend(roof, WHITE, 120));
    t.fillRect(x - 15, ridgeY - 22, 30, 1, roofE);

    // ---- the windows -------------------------------------------------
    // Five of them: three along the ground floor, two upstairs.
    static const int8_t WX[5] = { -13, -3, 7, -8, 3 };
    static const int8_t WY[5] = {  -9, -9, -9, -20, -20 };
    for (uint8_t i = 0; i < 5; i++) {
        uint32_t h = (uint32_t)(i + 3) * 2654435761u;
        h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
        // Each window on its own period, none of them harmonics of the
        // others, so the row never resynchronises into a pulse. The
        // periods are long on purpose: at two to seven seconds this read
        // as a string of fairy lights blinking, which is a decoration.
        // At six to seventeen it reads as rooms whose light is changing
        // because somebody in them moved.
        const float per = 6200.0f + (float)(h % 11000u);
        float k = 0.55f + 0.45f * sinf((float)now / per + (float)(h % 628u) * 0.01f);
        // One of them has a fire in it and flickers fast and shallow.
        if ((h & 3u) == 0u) k = 0.74f + 0.26f * sinf((float)now / 340.0f);
        // And occasionally a window is simply dark -- somebody went to
        // bed. A slow square wave with a long duty cycle, per window.
        const uint32_t slot = (uint32_t)(now / 21000u) + i * 7u;
        uint32_t hs = slot * 2246822519u; hs ^= hs >> 13;
        // Knocking overrides all of that. There are five windows and the door
        // takes five knocks, so each one lights a room and stays lit: by the
        // fifth the whole lodge is awake. That is the feedback the Starfield
        // eye taught us a multi-step trigger cannot do without -- without it
        // the player has no idea the first four did anything.
        const bool knocked = (i < lodgeKnocks());
        const bool out = !knocked && ((hs % 100u) < 22u);
        const float b = knocked ? 1.0f : (out ? 0.06f : k);
        const uint16_t glow = t.color565((uint8_t)(255 * lit),
                                         (uint8_t)((150 + 90 * b) * lit * b + 30),
                                         (uint8_t)(60 * b * lit));
        const int wx = x + WX[i], wy = ridgeY + WY[i];
        t.fillRect(wx - 1, wy - 1, 7, 7, frame);
        t.fillRect(wx, wy, 5, 5, blend(beam, glow, (uint16_t)(60 + b * 195.0f)));
        // Warm spill on the wall beneath a bright one. Two rectangles,
        // and it is what makes the light look like it is coming OUT.
        if (b > 0.55f && !out)
            t.fillRect(wx - 1, wy + 5, 7, 2, blend(beam, glow, (uint16_t)(b * 90.0f)));
    }
    // Door, with light spilling onto the snow in front of it.
    t.fillRect(x + 12, ridgeY - 8, 5, 8, frame);
    t.fillRect(x + 13, ridgeY - 7, 3, 7, blend(beam, (uint16_t)0xFDEB,
                                               (uint16_t)(170 * lit)));
    t.fillRect(x + 11, ridgeY, 8, 2, blend(roof, (uint16_t)0xFE4D,
                                           (uint16_t)(110 * lit)));
    // Chimney and its smoke, leaning with the same wind as everything else.
    t.fillRect(x - 9, ridgeY - 32, 4, 7, beamD);
    t.fillRect(x - 10, ridgeY - 33, 6, 2, blend(roof, WHITE, 90));
    for (uint8_t i = 0; i < 4; i++) {
        const float ag = fmodf((float)now / 700.0f + (float)i * 0.9f, 4.0f);
        const int sx = x - 7 + (int)(sinf(ag * 1.3f) * 5.0f + ag * 2.4f);
        const int sy = ridgeY - 35 - (int)(ag * 5.0f);
        if (sy < 2) continue;
        t.fillRect(sx, sy, 2 + (int)ag, 2, blend(haze, WHITE, (uint16_t)(90 - ag * 18.0f)));
    }
}

// A rider who has just lost it. Three beats: the tumble, where his gear
// is still leaving; the sit, where he is face down and not moving; and
// the pickup. The middle beat is the joke -- a crash that resolves in
// four frames reads as a glitch, and one that holds still for a second
// reads as a person having a bad time.
static void snowWreck(TFT_eSPI& t, int x, int y, uint32_t age, uint8_t kind, uint8_t var) {
    const uint16_t skin = (uint16_t)0xF611;
    uint16_t coat = (uint16_t)0x2A7A, pant = (uint16_t)0x2D83;
    uint16_t hat  = (uint16_t)0xE101,  gear = (uint16_t)0xFE83;
    if (var == 1) { coat = (uint16_t)0xE163; pant = (uint16_t)0x1905;
                    hat = (uint16_t)0xFE83; }
    else if (var == 2) { coat = (uint16_t)0xEF7E; pant = (uint16_t)0x91FA;
                         hat = (uint16_t)0x2D83; }
    if (kind) gear = (uint16_t)0xFB02;        // a board, not skis
    const uint16_t coatL = blend(coat, WHITE, 90), pantD = blend(pant, BLACK, 80);

    // How far the debris has travelled. It stops where it lands: gear
    // that keeps sliding while he sits there is a cartoon, and the
    // stillness is what sells this.
    const float fly = (age < 420u) ? (float)age / 420.0f : 1.0f;
    const int   d   = (int)(fly * 13.0f);
    const int   up  = (age < 420u) ? (int)((1.0f - fly) * 14.0f) : 0;

    // The gear, thrown clear.
    if (kind) {
        t.fillRect(x + 6 + d, y - 3 - up, 18, 3, gear);
        t.fillRect(x + 6 + d, y - up, 18, 1, blend(gear, BLACK, 80));
    } else {
        t.fillRect(x - 14 - d, y - 2, 14, 2, gear);
        t.fillRect(x + 7 + d, y - 9 - up, 3, 13, gear);
    }
    t.fillRect(x - 17 - d, y - 5, 8, 1, (uint16_t)0x3A09);    // a pole
    t.fillRect(x + 12 + d, y - 7 - up / 2, 1, 8, (uint16_t)0x3A09);

    // Him. Face down at first, then up on one elbow, then sitting.
    if (age < 420u) {
        t.fillRect(x - 9, y - 7, 18, 6, coat);
        t.fillRect(x - 9, y - 7, 18, 2, coatL);
        t.fillRect(x - 13, y - 4, 5, 3, pant);
        t.fillRect(x + 8,  y - 9, 6, 4, pantD);
        t.fillRect(x - 4, y - 11, 7, 5, skin);
        t.fillRect(x - 6 + (int)(fly * 8.0f), y - 20 - up, 8, 4, hat);   // hat in the air
    } else {
        t.fillRect(x - 8, y - 9, 15, 8, coat);
        t.fillRect(x - 8, y - 9, 15, 2, coatL);
        t.fillRect(x - 12, y - 4, 6, 3, pant);
        t.fillRect(x + 6,  y - 5, 6, 4, pant);
        t.fillRect(x - 3, y - 16, 8, 7, skin);
        // Eyes shut. Two dashes, and they do more than a whole face would.
        t.fillRect(x - 2, y - 13, 2, 1, (uint16_t)0x3943);
        t.fillRect(x + 2, y - 13, 2, 1, (uint16_t)0x3943);
        t.fillRect(x - 4, y - 20, 9, 4, hat);
        // An arm going up to check the head is still there.
        if (age > 900u) t.fillRect(x + 4, y - 22, 3, 7, coat);
    }
    // Snow still settling out of the air where he went in.
    for (uint8_t i = 0; i < 5; i++) {
        const int px = x - 12 + i * 6 + (int)(fly * ((i & 1) ? 4 : -4));
        const int py = y - 14 - (int)((1.0f - fly) * 10.0f) + (i % 3) * 4;
        t.fillRect(px, py, 2, 2, blend(WHITE, (uint16_t)0xC6BD, (uint16_t)(fly * 160.0f)));
    }
}

static void snowPine(TFT_eSPI& t, int x, int y, int h, bool snowy, uint16_t haze, uint16_t mix,
                     float bend = 0.0f, uint8_t load = 0) {
    if (h < 8) return;
    // Blue kept under 30 on every green: this panel quantises blue to
    // 0/85/170/255, so anything near 42 rounds UP and the tree lands on
    // a teal slate instead of a colour a tree could be.
    const uint16_t deep = blend((uint16_t)0x09E1, haze, mix);
    const uint16_t dk   = blend((uint16_t)0x0AE1, haze, mix);
    const uint16_t md   = blend((uint16_t)0x1BE2, haze, mix);
    const uint16_t lt   = blend((uint16_t)0x3503, haze, mix);
    const uint16_t tip  = blend((uint16_t)0x6645, haze, mix);
    const uint16_t bark = blend((uint16_t)0x61E3, haze, mix);
    const uint16_t snow = blend((uint16_t)0xEFBF, haze, mix);
    const int w = (h * 58) / 100;

    // Trunk, with its own shaded side.
    const int tw = (h > 40) ? 6 : 4;
    t.fillRect(x - tw / 2, y - (h * 22) / 100, tw, (h * 22) / 100, bark);
    t.fillRect(x - tw / 2, y - (h * 22) / 100, tw / 2, (h * 22) / 100,
               blend(bark, BLACK, 70));

    // Small trees on the far ridge get the cheap version -- at 24 px the
    // detail below is invisible and it is six of them every frame.
    if (h < 34) {
        const int base[3] = { 22, 48, 72 }, wid[3] = { 100, 74, 46 };
        for (int ti = 0; ti < 3; ti++) {
            const int bw = (w * wid[ti]) / 100, by = y - (h * base[ti]) / 100;
            const int th = (h * 36) / 100;
            for (int r = 0; r < 4; r++) {
                const int rw = bw - (bw * r * 88) / 400, ry = by - (th * r) / 4;
                if (rw < 2) continue;
                t.fillRect(x - rw / 2, ry - th / 4 - 1, rw, th / 4 + 2, (r < 2) ? dk : md);
            }
        }
        return;
    }

    // ---- the full version -------------------------------------------
    // Two changes do all the work. First, the rows do NOT taper cleanly:
    // the little jumps back out are branch tips catching light, and a
    // monotonic taper is exactly what made these read as a striped
    // triangle rather than as a tree.
    //
    // Second, the shading runs ACROSS the tree, not down it. Banding by
    // row is the thing the eye reads as stripes; banding by side is what
    // it reads as a lit object. The moon sits low on the left in this
    // scene, so the left face is lit and the right is in shadow.
    static const uint8_t ROW_W[6] = { 100, 86, 94, 72, 78, 52 };
    const int base[3] = { 20, 46, 70 }, wid[3] = { 100, 78, 52 };
    for (int ti = 0; ti < 3; ti++) {
        const int bw = (w * wid[ti]) / 100;
        const int by = y - (h * base[ti]) / 100;
        const int th = (h * 38) / 100;
        // WIND. The offset grows with height, which is the whole trick:
        // a uniform shift reads as three tiers sliding sideways, and a
        // height-weighted one reads as a trunk bending. Costs nothing --
        // it moves rectangles that were being drawn anyway.
        const int bx = x + (int)(bend * (float)(ti + 1) * 0.8f);
        // Lower tiers sit in their own shade; the crown gets the light.
        const uint16_t core  = (ti == 0) ? deep : ((ti == 1) ? dk : md);
        const uint16_t face  = (ti == 0) ? dk   : ((ti == 1) ? md : lt);
        const uint16_t edge  = (ti == 2) ? tip  : lt;
        for (int r = 0; r < 6; r++) {
            int rw = (bw * ROW_W[r]) / 100 - (bw * r * 62) / 600;
            if (rw < 3) continue;
            const int ry = by - (th * r) / 6;
            const int rh = th / 6 + 2;
            const int rx = bx - rw / 2;
            // shadow half, lit half, then a bright tip on the lit edge
            t.fillRect(rx, ry - rh, rw, rh, core);
            t.fillRect(rx, ry - rh, (rw * 46) / 100, rh, face);
            if (rw > 7) t.fillRect(rx, ry - rh, 2, rh, edge);
        }
        // A dark notch under each tier so the tiers separate instead of
        // merging into one cone.
        if (bw > 9) t.fillRect(bx - bw / 2 + 2, by - 1, bw - 4, 1, deep);
        if (snowy && bw > 9) {
            // Snow sits on the branch tops, not in an even bar across --
            // three short runs read as settled snow, one long one reads
            // as a stripe, which is the same mistake in a lighter colour.
            // SNOW LOAD. The runs grow with what the tree has caught, so
            // a hillside during a squall whitens tree by tree instead of
            // all at once. load is 0..255 and lives in SnowObj::b.
            const int L = 60 + (int)load * 195 / 255;
            t.fillRect(bx - bw / 2 + 1, by - 3, (bw * 30 * L) / 25500, 2, snow);
            t.fillRect(bx - (bw * 8) / 100, by - 4, (bw * 26 * L) / 25500, 2, snow);
            t.fillRect(bx + (bw * 22) / 100, by - 3, (bw * 22 * L) / 25500, 2, snow);
            if (load > 150) {
                // Heavily loaded: it starts to sit on top of the tier
                // rather than just along its front edge.
                t.fillRect(bx - bw / 2 + 3, by - 5, (bw * 34) / 100, 1, snow);
                t.fillRect(bx + (bw * 4) / 100, by - 6, (bw * 24) / 100, 1, snow);
            }
        }
    }
    // Leader at the very top -- it gets the full bend, being furthest up.
    const int lx = x + (int)(bend * 3.2f);
    t.fillRect(lx - 1, y - h - 2, 3, 5, lt);
    t.fillRect(lx - 1, y - h - 2, 1, 5, tip);
    if (load > 110) t.fillRect(lx - 1, y - h - 3, 3, 1, snow);
}

static void snowSkier(TFT_eSPI& t, int x, int y, int8_t carve, uint8_t trick,
                      uint8_t var = 0) {
    const int l = carve * 2;
    const uint16_t ski = (uint16_t)0xFE83, boot = (uint16_t)0x2146;
    const uint16_t skin = (uint16_t)0xF611;
    // Three of them share the hill now, so they cannot share a jacket.
    // Only the coat, trousers and hat change -- the silhouette is the
    // same person, which is the point; the colour is what says it is a
    // different one.
    uint16_t pant = (uint16_t)0x2D83, coat = (uint16_t)0x2A7A;
    uint16_t coatL = (uint16_t)0x7D1F, arm = (uint16_t)0xE2B3;
    uint16_t hat = (uint16_t)0xE101;
    if (var == 1) {
        coat = (uint16_t)0xE163;  coatL = (uint16_t)0xFC6D;
        pant = (uint16_t)0x1905;   hat   = (uint16_t)0xFE83;
        arm  = (uint16_t)0xFE2C;
    } else if (var == 2) {
        coat = (uint16_t)0xEF7E; coatL = (uint16_t)0xFFFF;
        pant = (uint16_t)0x91FA;  hat   = (uint16_t)0x2D83;
        arm  = (uint16_t)0x3A09;
    }
    const uint16_t pole = (uint16_t)0x3A09;
    if (trick >= 3) {
        // Backflip. No rotation on this display, so it is four discrete
        // tucked orientations -- the same trick the Potsy flip uses,
        // and the same reason: a lookup table is the only rotation there
        // is. trick carries the frame as 3 + (0..3).
        const uint8_t f = (uint8_t)(trick - 3);
        const int cy = y - 16;
        t.fillRect(x - 7, cy - 7, 15, 14, pant);            // tucked ball
        t.fillRect(x - 5, cy - 5, 11, 8,  coat);
        static const int8_t SK[4][4] = { {-11,-2, 11,2}, {-2,-11, 2,11},
                                         { 11, 2,-11,-2}, { 2, 11,-2,-11} };
        t.fillRect(x + SK[f][0] - 1, cy + SK[f][1] - 1, (f & 1) ? 3 : 11, (f & 1) ? 11 : 3, ski);
        t.fillRect(x + SK[f][2] - 1, cy + SK[f][3] - 1, (f & 1) ? 3 : 11, (f & 1) ? 11 : 3, ski);
        t.fillRect(x - 3, cy - 9, 7, 4, hat);
        return;
    }
    if (trick == 1) {                 // tuck: knees up, skis crossed
        t.fillRect(x - 10, y - 6, 13, 2, ski);
        t.fillRect(x - 3,  y - 9, 13, 2, ski);
        t.fillRect(x - 5, y - 14, 11, 7, pant);
    } else if (trick == 2) {          // spread eagle
        t.fillRect(x - 13, y - 4, 12, 2, ski);
        t.fillRect(x + 2,  y - 4, 12, 2, ski);
        t.fillRect(x - 6, y - 14, 12, 7, pant);
    } else {
        t.fillRect(x - 9 + l * 2, y - 2, 12, 2, ski);
        t.fillRect(x - 2 + l * 2, y,     12, 2, ski);
        t.fillRect(x - 4 + l, y - 8, 4, 6, boot);
        t.fillRect(x + 1 + l, y - 8, 4, 6, boot);
        t.fillRect(x - 5 + l, y - 15, 10, 8, pant);
    }
    t.fillRect(x - 5, y - 24, 11, 10, coat);
    t.fillRect(x - 5, y - 24, 11, 3,  coatL);
    if (trick == 2) { t.fillRect(x - 12, y - 25, 7, 4, arm); t.fillRect(x + 6, y - 25, 7, 4, arm); }
    else            { t.fillRect(x - 9,  y - 23, 4, 7, arm); t.fillRect(x + 6, y - 23, 4, 7, arm); }
    t.fillRect(x - 3, y - 30, 7, 6, skin);
    t.fillRect(x - 2, y - 28, 2, 2, (uint16_t)0x3943);
    t.fillRect(x + 1, y - 28, 2, 2, (uint16_t)0x3943);
    t.fillRect(x - 4, y - 34, 9, 4, hat);
    t.fillRect(x - 4, y - 31, 9, 2, (uint16_t)0xF7BF);
    t.fillRect(x - 1, y - 37, 3, 3, WHITE);
    if (!trick) {
        t.drawLine(x - 8, y - 21, x - 13, y - 1, pole);
        t.drawLine(x + 9, y - 21, x + 13, y - 1, pole);
    }
}

// bulge > 0 fattens the gut -- he is full. Used by the eat sequence and
// nothing else, which is why it is a plain int rather than a pose.
// A snowboarder, at the same scale as the skier and deliberately a
// different silhouette: one plank instead of two, a wide stance with the
// shoulders square across the hill rather than pointed down it, no poles,
// and a beanie instead of a bobble hat. At 35 px tall the board and the
// stance are the entire difference, so both are drawn a shade larger than
// strict scale would ask for -- readable beats accurate at this size.
static void snowBoarder(TFT_eSPI& t, int x, int y, int8_t carve, uint8_t trick,
                        uint8_t var = 0) {
    const int l = carve * 2;
    const uint16_t skin = (uint16_t)0xF611, boot = (uint16_t)0x18C4;
    const uint16_t eye  = (uint16_t)0x3943;
    uint16_t deck = (uint16_t)0xFB02, deckD = (uint16_t)0xB1C1;
    uint16_t coat = (uint16_t)0x91FA, coatL = (uint16_t)0xC47F;
    uint16_t pant = (uint16_t)0x2146,  beanie = (uint16_t)0xFE83;
    if (var == 1) {
        deck = (uint16_t)0x2657; deckD = (uint16_t)0x140F;
        coat = (uint16_t)0x1905;   coatL = (uint16_t)0x634F;
        pant = (uint16_t)0xCE5A; beanie = (uint16_t)0xFB02;
    } else if (var == 2) {
        deck = (uint16_t)0xFF45; deckD = (uint16_t)0xB4A1;
        coat = (uint16_t)0xE163;  coatL = (uint16_t)0xFC6D;
        pant = (uint16_t)0x2146;   beanie = (uint16_t)0xF79E;
    }

    if (trick >= 3) {
        // A spin, as four discrete orientations of the board around a
        // tucked rider. Same lookup table the skier's backflip uses, and
        // the same reason for it: nothing on this display rotates.
        const uint8_t f = (uint8_t)(trick - 3);
        const int cy = y - 17;
        t.fillRect(x - 7, cy - 7, 14, 14, coat);
        t.fillRect(x - 7, cy - 7, 14, 3, coatL);
        t.fillRect(x - 5, cy + 1, 10, 6, pant);
        static const int8_t BD[4][4] = { { -14,  4, 28,  4 }, { -10, -12, 20, 22 },
                                         { -14, -8, 28,  4 }, {  -9, -12, 18, 22 } };
        t.fillRect(x + BD[f][0], cy + BD[f][1], BD[f][2], BD[f][3],
                   ((f & 1) != 0) ? deckD : deck);
        t.fillRect(x - 3, cy - 11, 7, 4, beanie);
        return;
    }

    // The plank, with a lit top sheet and a dark edge under it.
    t.fillRect(x - 13 + l, y - 2, 27, 3, deck);
    t.fillRect(x - 13 + l, y + 1, 27, 1, deckD);
    t.fillRect(x - 15 + l, y - 4, 3, 4, deck);          // nose kick
    t.fillRect(x + 13 + l, y - 4, 3, 4, deck);          // tail kick
    // Bindings set wide apart. A stance this wide is most of what says
    // snowboard rather than ski from thirty pixels away.
    t.fillRect(x -  9 + l, y - 7, 6, 5, boot);
    t.fillRect(x +  4 + l, y - 7, 6, 5, boot);

    if (trick == 1) {
        // Indy grab: knees folded up, trailing hand down on the deck.
        t.fillRect(x - 6, y - 15, 13, 8, pant);
        t.fillRect(x - 6, y - 25, 13, 10, coat);
        t.fillRect(x - 6, y - 25, 13, 3, coatL);
        t.fillRect(x - 12, y - 16, 6, 4, coat);         // reaching arm
        t.fillRect(x + 7, y - 27, 5, 8, coat);          // other arm up
    } else if (trick == 2) {
        // Method: back arched, board pulled up behind him.
        t.fillRect(x - 6, y - 16, 13, 9, pant);
        t.fillRect(x - 7, y - 26, 14, 11, coat);
        t.fillRect(x - 7, y - 26, 14, 3, coatL);
        t.fillRect(x - 13, y - 28, 7, 4, coat);         // lead arm thrown out
        t.fillRect(x + 6, y - 20, 6, 4, coat);
    } else {
        t.fillRect(x - 6 + l / 2, y - 16, 13, 10, pant);
        t.fillRect(x - 7, y - 26, 14, 11, coat);
        t.fillRect(x - 7, y - 26, 14, 3, coatL);
        // Arms out across the hill for balance -- the boarder's tell.
        t.fillRect(x - 13, y - 25, 6, 4, coat);
        t.fillRect(x +  7, y - 23, 6, 4, coat);
    }
    t.fillRect(x - 4, y - 32, 9, 6, skin);
    t.fillRect(x - 2, y - 30, 2, 2, eye);
    t.fillRect(x + 2, y - 30, 2, 2, eye);
    t.fillRect(x - 5, y - 36, 11, 5, beanie);
    t.fillRect(x - 5, y - 37, 11, 2, blend(beanie, WHITE, 90));
}

// A rooster tail off the uphill edge. It scales with how hard he is
// actually turning -- strongest through the middle of a carve, nothing
// at all through the transition -- so it appears and disappears with the
// turn instead of trailing him like a permanent exhaust, which is what
// made the first version look like a smoke machine.
static void snowSpray(TFT_eSPI& t, int x, int gy, int8_t carve, float power, uint32_t now) {
    if (power < 0.45f) return;                 // nothing through the flat part
    const uint16_t pw = blend(WHITE, (uint16_t)0xCF1E, 70);
    const int n = 2 + (int)(power * 2.6f);     // three or four, not eight
    for (int i = 0; i < n; i++) {
        const float ph = fmodf((float)now / 78.0f + (float)i * 2.1f, 5.0f);
        const int dx = -carve * (3 + (int)(ph * 2.4f));
        const int dy = -1 - (int)(ph * 1.05f) - ((i & 1) ? 1 : 0);
        const int sz = (ph < 2.2f) ? 2 : 1;
        t.fillRect(x + dx, gy + dy, sz, sz, ((i % 3) != 0) ? pw : WHITE);
    }
}

// holding: put the arms in the reaching pose regardless of what the
// face is doing. The inspection needs his hands out in front while his
// mouth is still SHUT -- the jaw only opens once he has decided -- and
// the arm branch used to key entirely off the pose, so there was no way
// to have one without the other.
static void snowYeti(TFT_eSPI& t, int x, int y, uint32_t now, YPose pose, int bulge = 0,
                     bool holding = false, int holdDX = 0, int holdDY = 0,
                     const YetiRig* rig = nullptr) {
    // Mid grey, not off-white. At (201,206,214) he quantised to
    // (219,219,255) -- within one palette step of the snow he stands on,
    // so his whole body vanished and he read as a floating head. The
    // reference sprite is plainly grey against white for the same reason.
    const uint16_t fur = (uint16_t)0x94D5, furHi = (uint16_t)0xCE9B;
    const uint16_t furS = (uint16_t)0x6350, mane = (uint16_t)0x7BF1;
    const uint16_t head = (uint16_t)0x31A7,   limb = (uint16_t)0x2987;
    const uint16_t eye = (uint16_t)0xF922,   tooth = (uint16_t)0xFE83;
    const uint16_t claw = (uint16_t)0xEF7E;

    if (pose == YPose::DOWN) {
        // Face down in the snow, legs still going. The funniest of the
        // five and the cheapest -- it is the same parts, on their side.
        const int kick = (int)(sinf((float)now / 90.0f) * 4.0f);
        t.fillRect(x - 18, y - 12, 34, 10, fur);
        t.fillRect(x - 18, y - 12, 34, 3,  furHi);
        t.fillRect(x + 14, y - 14, 14, 9,  head);
        t.fillRect(x + 12, y - 16, 6, 4,   mane);
        t.fillRect(x - 24, y - 10, 8, 4,   limb);
        t.fillRect(x - 22, y - 20 + kick, 4, 10, limb);
        t.fillRect(x - 14, y - 22 - kick, 4, 11, limb);
        t.fillRect(x + 18, y - 6, 6, 3, tooth);
        return;
    }
    // A rig (the pet's dances) brings its own everything: no bob, its own
    // lean and hips, a hop, and a crouch that lowers the body while the
    // feet stay planted -- B is the body line, Bf the feet.
    const int bob = rig ? 0 : (int)(sinf((float)now / (pose == YPose::WINDED ? 260.0f : 90.0f))
                                    * (pose == YPose::WINDED ? 2.5f : 1.5f));
    const int cr = rig ? rig->crouch : 0;
    const int Bf = y - bob - (rig ? rig->hop : 0);
    const int B = Bf + cr;
    if (rig) bulge = rig->bulge;
    const int lean = rig ? rig->lean : ((pose == YPose::WINDED) ? 4 : ((pose == YPose::RECOIL) ? -6 : 0));
    // The legs were detached, twice over. The body's six rows start at
    // B-38 and are 22 tall, so the belly ends at B-16 -- and the legs
    // started at B-13, leaving three pixels of night between his hips
    // and his torso. Worse, `lean` moved the body and not the legs, so
    // WINDED and RECOIL slid the whole torso six pixels off them.
    //
    // Legs now start at B-17, one pixel INTO the bottom body row so
    // there is no seam at any bob offset, and they carry half the lean:
    // his hips move with him, just less than his shoulders do.
    const int hip = rig ? rig->hip : lean / 2;
    // A gait, in opposition. Free -- it moves rectangles that were being
    // drawn anyway -- and a running character with rigid legs was the
    // other half of why he read as a cardboard cutout.
    const int gait = (!rig && pose == YPose::RUN) ? (int)(sinf((float)now / 90.0f) * 4.0f) : 0;
    t.fillRect(x - 8 + hip, B - 17, 4, 15 - cr, limb);
    t.fillRect(x + 4 + hip, B - 17, 4, 15 - cr, limb);
    // Feet swing fore and aft, and the trailing one lifts off the snow.
    t.fillRect(x - 12 + hip + gait, Bf - 3 - ((gait > 2) ? 1 : 0) - (rig ? rig->lLift : 0), 8, 3, limb);
    t.fillRect(x +  4 + hip - gait, Bf - 3 - ((gait < -2) ? 1 : 0) - (rig ? rig->rLift : 0), 8, 3, limb);
    // The torso, drawn once the arm that goes behind him (a rig's) is down.
    auto drawBody = [&]() {
        static const int8_t  gw[6] = { 8, 10, 11, 11, 10, 8 };
        static const uint8_t gh[6] = { 3, 3, 4, 5, 4, 3 };
        int yy = B - 38;
        for (int i = 0; i < 6; i++) {
            const int extra = (bulge && i >= 1 && i <= 4) ? bulge : 0;
            t.fillRect(x - gw[i] - extra + lean, yy, (gw[i] + extra) * 2, gh[i], fur);
            yy += gh[i];
        }
        t.fillRect(x - 11 + lean, B - 33, 3, 14, furS);
        t.fillRect(x + 6 + lean,  B - 35, 4, 12, furHi);
    };
    // ---- arms: shoulder, elbow, hand ---------------------------------
    // What was here before was two dark bars floating beside him. The arm
    // rect ran y B-40..B-28 at x-20..x-16, while the torso's widest row
    // only reaches x-11 -- a five to six pixel channel of background down
    // the whole arm, with the top two rows above the torso entirely,
    // since the body does not start until B-38. Against white snow, with
    // the arms in near-black limb and the body in pale fur, they read as
    // two objects rather than as one animal.
    //
    // The joint is now at x +/- 7, B-34, which is INSIDE the second body
    // row (that one runs -10..10 across B-35..B-32), and the upper arm is
    // drawn in FUR rather than limb, so it emerges from the creature
    // instead of being bolted to the side of it. Only the forearm goes
    // dark. The colour change does as much work here as the geometry.
    const int jy = B - 34;
    auto arm = [&](int sd) {
        int ex, ey, hx, hy;
        if (rig) {
            // Straight from the rig: whatever the dance says this frame.
            const int8_t* a = rig->arms[sd < 0 ? 0 : 1];
            ex = a[0]; ey = a[1]; hx = a[2]; hy = a[3];
        } else if (holding || pose == YPose::EAT || pose == YPose::RECOIL) {
            // Reaching. Held rather than cycling -- this is a gesture with
            // a victim on the end of it, not a loop. holdDX/holdDY let the
            // eat sequence walk the hands from the snow up to eye level
            // and back in to the mouth.
            ex = sd * 13;          ey = -46 + holdDY / 2;
            hx = sd * 11 + 4 + holdDX; hy = -56 + holdDY;
        } else if (pose == YPose::WINDED) {
            // Hands down on his knees, barely moving.
            ex = sd * 13; ey = -30;
            hx = sd * 11; hy = -22 + (int)(sinf((float)now / 260.0f) * 1.5f);
        } else {
            // TUBE MAN. The whole arm ripples: the elbow leads and the
            // hand follows about a quarter cycle behind it. That LAG is
            // the entire reason it reads as loose rather than as merely
            // fast -- an arm whose parts all move in phase is a rigid arm
            // being waved, which is what the old swing looked like.
            //
            // The two sides run on opposite phases so he is never
            // symmetrical, which is the other half of it.
            const float ph = (float)now / 294.0f + (float)sd * 2.0f;
            const float a  = sinf(ph);
            const float b  = sinf(ph - 1.5f);
            ex = (int)((float)sd * (15.0f + a * 6.0f));
            ey = (int)(-42.0f + a * 7.0f);
            hx = (int)((float)sd * (17.0f + b * 10.0f));
            hy = (int)(-55.0f + b * 9.0f);
        }
        const int sx  = x + sd * 7 + lean, sy = jy;
        const int aex = x + ex + lean,     aey = B + ey;
        const int ahx = x + hx + lean,     ahy = B + hy;
        // Upper arm: fur, with a shaded core down the middle so it has
        // the same two-tone the rest of him does.
        t.drawWideLine(sx, sy, aex, aey, 7, fur);
        t.drawWideLine(sx, sy, aex, aey, 4, furS);
        // Forearm, dark, and a patch over the elbow so the corner between
        // the two segments does not notch.
        t.drawWideLine(aex, aey, ahx, ahy, 5, limb);
        t.fillRect(aex - 3, aey - 3, 6, 6, fur);
        t.fillRect(ahx - 3, ahy - 2, 7, 5, limb);
        for (int c = 0; c < 3; c++) {
            const int e = (c == 1) ? 1 : 0;
            t.fillRect(ahx - 4 + c * 3, ahy + 3 - e, 2, 4 + e, claw);
        }
    };
    const int behind = rig ? rig->behind : 0;
    if (behind) arm(behind);
    drawBody();
    for (int sd = -1; sd <= 1; sd += 2) if (sd != behind) arm(sd);
    // The head can click a pixel off the body (a rig's headShift); eyes can
    // go dark for a blink; the mouth opens as wide as the rig says.
    const int hl = lean + (rig ? rig->headShift : 0);
    t.fillRect(x - 11 + hl, B - 52, 22, 4, mane);
    t.fillRect(x - 13 + hl, B - 50, 3, 7, mane);
    t.fillRect(x + 10 + hl, B - 50, 3, 7, mane);
    t.fillRect(x - 10 + hl, B - 49, 20, 13, head);
    if (!rig || !rig->eyesOff) {
        t.fillRect(x - 7 + hl, B - 45, 6, 4, eye);
        t.fillRect(x + 1 + hl, B - 45, 6, 4, eye);
        t.fillRect(x - 7 + hl, B - 46, 3, 2, eye);
        t.fillRect(x + 4 + hl, B - 46, 3, 2, eye);
    }
    const int th = rig ? rig->mouth : ((pose == YPose::EAT) ? 7 : ((pose == YPose::WINDED) ? 6 : 4));
    t.fillRect(x - 7 + hl, B - 40, 14, th, tooth);
    for (int i = 0; i < 4; i++) t.fillRect(x - 4 + i * 3 + hl, B - 40, 1, th, head);
    if (!rig && pose == YPose::EAT) t.fillRect(x - 7 + hl, B - 40 + th / 2, 14, 1, head);
}

// He is not only the hill's any more: the pet draws him too. Two of his five
// poses are all a visit needs -- the gait he chases with, and standing about.
void drawYeti(TFT_eSPI& t, int x, int baseY, uint32_t now, YetiPose pose) {
    YPose p = YPose::WINDED;
    switch (pose) {
    case YetiPose::WALK:   p = YPose::RUN;    break;
    case YetiPose::NAP:    p = YPose::DOWN;   break;
    case YetiPose::FLINCH: p = YPose::RECOIL; break;
    case YetiPose::STAND:  break;
    }
    snowYeti(t, x, baseY, now, p);
}

void drawYetiRig(TFT_eSPI& t, int x, int baseY, uint32_t now, const YetiRig& r) {
    snowYeti(t, x, baseY, now, YPose::WINDED, 0, false, 0, 0, &r);
}

// Anything the background needs drawn ON TOP of the mascot. Called by
// ui_clear after Potsy and the idle-event flourishes, before the title
// bar (which owns its own row and repaints it whole).
//
// Only the werewolf's bubble uses this so far. It is here rather than in
// drawFire because drawFire runs first by definition -- it is the
// background -- and a speech bubble is the one thing in a scene that
// cannot afford to be half-covered. Everything else the fire draws is
// happy to be occluded by the mascot; text is not.
void drawBackgroundOverlay(TFT_eSPI& t, uint32_t now) {
    // Stale guard, same shape as the moon's: a background switch does
    // not clear these, so an old position must not paint a ghost.
    if (s_wolfSayY < 0 || (now - s_wolfSayAt) > 250u) return;
    const int w = s_wolfSayW;
    const int yStart = s_wolfSayTop;
        auto wolfBubble = [&](const char* txt, int by, uint8_t dim, bool big) {
            // The howl is the 6x8 font doubled everywhere; the lines are the
            // pets' face, like the owl's (11 high at the 6x8 font, as before).
            const uint8_t callerFont = t.textfont;
            if (big) { t.setTextFont(1); t.setTextSize(2); } else petFontOn(t);
            const int bw = t.textWidth(txt) + (big ? 11 : 7);
            const int bh = big ? 20 : t.fontHeight() + 3;
            int bx = w - 2 - bw;
            if (bx < 1)          bx = 1;
            if (by < yStart + 1) by = yStart + 1;
            const uint16_t paper = blend(BG, (uint16_t)0xEF5B, dim);
            const uint16_t ink   = blend(BG, (uint16_t)0x1061, dim);
            t.fillRect(bx, by, bw, bh, paper);
            t.drawRect(bx, by, bw, bh, ink);
            // Tail under the wolf, not under the corner of the bubble.
            int tailX = s_wolfSayX - 3;
            if (tailX < bx + 2)      tailX = bx + 2;
            if (tailX > bx + bw - 6) tailX = bx + bw - 6;
            t.drawFastHLine(tailX, by + bh,     4, paper);
            t.drawFastHLine(tailX, by + bh + 1, 2, paper);
            t.drawPixel(tailX - 1, by + bh, ink);
            t.setTextColor(ink, paper);
            t.setCursor(bx + 4, by + (big ? 4 : 2));
            t.print(txt);
            t.setTextFont(callerFont);
            t.setTextSize(1);
        };

        if (s_wolfSayKind == 1) {
            wolfBubble("Don't Be a SKID!", s_wolfSayY, 255, false);
        } else if (s_wolfSayKind == 2) {
            // Echoes come in behind the note and step up and back as the
            // sound rolls off the valley -- drawn first so the loud one
            // sits in front of them.
            const float k = s_wolfHowlK;
            // One echo, not two. The howl puts s_wolfSayY near the top of
            // the band already, so a second one stacked above it just
            // clamped to the same line and the pair drew on top of each
            // other -- a bubble jammed under the title bar reads as a
            // fault, not as distance.
            if (k > 0.20f) wolfBubble("awooo...", s_wolfSayY - 22, 110, false);
            wolfBubble("AWOOOO!", s_wolfSayY, 255, true);
        }
    if (s_wolfSayKind == 1) {
        wolfBubble("Don't Be a SKID!", s_wolfSayY, 255, false);
    } else if (s_wolfSayKind == 2) {
        // Echoes come in behind the note and step up and back as the
        // sound rolls off the valley -- drawn first so the loud one sits
        // in front of them.
        const float k = s_wolfHowlK;
        if (k > 0.20f) wolfBubble("awooo...", s_wolfSayY - 22, 110, false);
        wolfBubble("AWOOOO!", s_wolfSayY, 255, true);
    }
}

void drawSnowfall(TFT_eSPI& t, uint32_t now, int yStart, int yEnd) {
#if defined(CYD)
    // Not built on CYD: five animated backdrops cost ~48 KB and the board has
    // no room in the OTA slot. Settings::backgroundSelectable() keeps this one
    // out of the picker and load() moves anyone saved onto it, so all this body
    // has left to do is keep the call sites compiling.
    drawFireflies(t, now, yStart, yEnd);
#else
    bgst_snow::State& bgS = bgState<bgst_snow::State>(BGS_SNOW);
    auto& s_flk = bgS.s_flk;
    auto& s_snowInit = bgS.s_snowInit;
    const int w = t.width();
    // One pixel of air above the counters. The bank already runs down
    // OVER the headline row -- that text sits at
    // countersTop - 34 and survives on any background because it is
    // drawn with a 24-pass black outline first. What it must not do is
    // butt straight into the counter numbers below, which are a plain
    // t.print with no outline at all: cyan on white snow is the one
    // combination here that genuinely cannot be read.
    //
    // s_bgTextTop, not s_bgFloor. This line was only ever about the text,
    // and the two stopped being the same row when the counters moved down
    // into the footer -- which left the whole hill ending nine pixels above
    // them with a black shelf in between. Nothing stands on this: the slope
    // riders stand on groundAt(), which is measured up from here.
    const int yBot  = ((s_bgTextTop > yStart + 40 && s_bgTextTop <= yEnd) ? s_bgTextTop : yEnd) - 1;
    const int bandH = yBot - yStart;
    if (bandH < 50) return;
    const int ridgeY = yStart + (bandH * 52) / 100;      // where the far plane stands

    if (!s_snowInit) {
        for (uint8_t i = 0; i < SNOW_N; i++) {
            s_flk[i].x = (float)random(0, w); s_flk[i].y = (float)random(yStart, yBot);
            s_flk[i].layer = (uint8_t)(i % 3); s_flk[i].ph = (uint8_t)random(0, 255);
        }
        for (uint8_t i = 0; i < SNOW_COLS; i++) { s_bankD[i] = (uint8_t)random(4, 9); s_trackD[i] = 0; }
        for (uint8_t i = 0; i < TREE_FAR; i++) { s_far[i].x = (float)(i * (w + 60) / TREE_FAR); s_far[i].a = (uint8_t)random(18, 28); }
        for (uint8_t i = 0; i < TREE_ACT; i++) {
            s_act[i].x = (float)(i * (w + 90) / TREE_ACT);
            s_act[i].a = (uint8_t)random(52, 70);
            s_act[i].b = (uint8_t)random(0, 90);          // starting snow load
        }
        s_lodgeX = (float)(w + 140);
        for (uint8_t i = 0; i < PROP_N; i++)   { s_prop[i].x = (float)(i * (w + 70) / PROP_N); s_prop[i].b = (uint8_t)(i % 3); }
        s_nearX = (float)(w + 120);
        s_iglooX = (float)(w + 40);         // the first one soon
        s_snLastMs = now; s_dawnAt = now;
        for (uint8_t i = 0; i < RIDER_N; i++) {
            s_rid[i].x = -40.0f; s_rid[i].air = 0.0f; s_rid[i].vy = 0.0f;
            s_rid[i].trick = 0;  s_rid[i].live = false;
            s_rid[i].crashAt = 0; s_rid[i].say = nullptr; s_rid[i].sayTil = 0;
            s_rid[i].kind = (uint8_t)((i == 1) ? 1 : 0);   // one boarder to open with
            s_rid[i].var  = i;
            // Staggered, so they come down the hill in a loose procession
            // rather than three abreast on the first pass.
            s_rid[i].next = now + 2200u + (uint32_t)i * 5200u;
        }
        s_cNext = now + 12000;
        s_snowInit = true;
    }

    uint32_t dt = now - s_snLastMs;
    if (dt > 200u) dt = 200u;
    const bool step = (now != s_snLastMs);
    if (step) s_snLastMs = now;
    const float ds = (float)dt / 16.0f;
    // ---- dawn --------------------------------------------------------
    const float dphase = (float)((now - s_dawnAt) % DAWN_CYCLE) / (float)DAWN_CYCLE;
    // 0 for most of the cycle, rising to 1 over the last third and back.
    float dawn = 0.0f;
    if (dphase > 0.62f) {
        dawn = (dphase < 0.80f) ? (dphase - 0.62f) / 0.18f : 1.0f - (dphase - 0.80f) / 0.20f;
        if (dawn < 0.0f) dawn = 0.0f;
    }

    // ---- weather -----------------------------------------------------
    if (step) {
        if (now >= s_wxNextAt) {
            const long r = random(0, 100);
            s_wxTarget = (r < 50) ? 0.12f + (float)random(0, 18) / 100.0f
                       : (r < 82) ? 0.36f + (float)random(0, 24) / 100.0f
                                  : 0.72f + (float)random(0, 26) / 100.0f;
            s_wxNextAt = now + (uint32_t)random(8000, 22000);
        }
        s_wxInten += (s_wxTarget - s_wxInten) * 0.0015f * ds;
        s_wxInten = (s_wxInten < 0.05f) ? 0.05f : (s_wxInten > 1.0f ? 1.0f : s_wxInten);
        s_wxWind = sinf((float)now / 5200.0f) * 0.5f + sinf((float)now / 1700.0f) * 0.22f * s_wxInten;
    }
    const float inten = s_wxInten * (1.0f - dawn * 0.55f);   // it clears at dawn
    const float wind  = s_wxWind;

    // ---- bank, and the tracks filling back in ------------------------
    if (step) {
        float& acc = bgS.acc;
        acc += ds;
        if (acc > 6.0f) {
            acc = 0.0f;
            for (uint8_t i = 0; i < SNOW_COLS; i++) {
                const float lean = 1.0f + wind * 0.8f * ((float)i / SNOW_COLS - 0.5f) * 2.0f;
                // Dawn melts it: the sun is the other half of the weather.
                const float melt = ((inten < 0.25f) ? 0.16f : 0.0f) + dawn * 0.45f;
                float d = (float)s_bankD[i] + inten * inten * 0.5f * (lean > 0.2f ? lean : 0.2f) - melt;
                d = (d < 2.0f) ? 2.0f : (d > (float)SNOW_MAXD ? (float)SNOW_MAXD : d);
                s_bankD[i] = (uint8_t)d;
                if (s_trackD[i]) s_trackD[i]--;          // snow fills the cut
            }
            for (uint8_t i = 1; i + 1 < SNOW_COLS; i++)
                s_bankD[i] = (uint8_t)(((int)s_bankD[i-1] + (int)s_bankD[i]*2 + (int)s_bankD[i+1]) / 4);
        }
    }
    auto groundAt = [&](int x) -> int {
        int c = x * SNOW_COLS / (w > 0 ? w : 1);
        c = (c < 0) ? 0 : (c >= SNOW_COLS ? SNOW_COLS - 1 : c);
        return yBot - (int)s_bankD[c] - ((w - x) * SNOW_RISE) / (w > 0 ? w : 1);
    };

    // ---- sky ---------------------------------------------------------
    // Colours picked by where they LAND. Blue quantises to 0/85/170/255
    // here, so a night sky needs blue well over 42 or it collapses to a
    // pure-green band -- which is exactly what the first pass did.
    const uint8_t wl = (uint8_t)(inten * 70.0f);
    // Endpoints spread wider than before, deliberately. A ramp is only
    // as smooth as the number of quantisation levels it actually crosses:
    // green 26 -> 146 passed four, where 10 -> 190 passes six, and red
    // now moves too. More boundaries crossed means more places the dither
    // has something to mix, which is what actually buys smoothness here.
    uint8_t tr = (uint8_t)(8 + wl),  tg = (uint8_t)(10 + wl),  tb = (uint8_t)(96 + inten * 44.0f);
    uint8_t br = (uint8_t)(54 + wl), bg = (uint8_t)(190 - wl / 3), bb = (uint8_t)(190 + inten * 40.0f);
    if (dawn > 0.01f) {
        // Sunrise is allowed low blue -- that is what makes it warm.
        tr = (uint8_t)(tr + dawn * 120.0f); tg = (uint8_t)(tg + dawn * 40.0f);
        tb = (uint8_t)(tb + dawn * 60.0f);
        br = (uint8_t)(br + dawn * 210.0f); bg = (uint8_t)(bg * (1.0f - dawn * 0.30f) + dawn * 40.0f);
        bb = (uint8_t)(bb * (1.0f - dawn * 0.70f));
    }
    const uint16_t skyTop = t.color565(tr, tg, tb);
    const uint16_t skyLow = t.color565(br, bg, bb);
    // Ordered dither, one row at a time. Blue has FOUR levels on this
    // panel, so a straight eighteen-band ramp could only ever show four
    // flat steps no matter how many bands it was cut into -- which is
    // why the sky read as stripes. Nudging each row's interpolation by a
    // repeating 4-row threshold pushes alternate rows either side of the
    // quantisation boundary, so the eye mixes them: about thirteen
    // apparent shades out of four real ones.
    //
    // The pixel count is identical to the band version. It costs ~150
    // more drawFastHLine calls and buys the single biggest visual
    // improvement available in this whole background.
    // Gentle on purpose. At +/-11 the nudge was large enough to flip the
    // GREEN channel too, which has eight levels and did not need help --
    // that showed as teal streaks rather than as a smooth ramp. At +/-6
    // it only crosses a boundary where one is genuinely close, which is
    // what dithering is supposed to do.
    static const int8_t SKY_DITH[4] = { -9, 4, 9, -4 };
    for (int y = DrawBand::top(yStart); y < DrawBand::bot(yBot); y++) {
        int k = ((y - yStart) * 255) / (bandH > 1 ? bandH - 1 : 1);
        k += SKY_DITH[(y - yStart) & 3];
        if (k < 0) k = 0;
        if (k > 255) k = 255;
        t.drawFastHLine(0, y, w, blend(skyTop, skyLow, (uint16_t)k));
    }
    // A helper for anything that has to sit ON the gradient: the sky is
    // dithered per row now, so a single sampled colour is wrong almost
    // everywhere. This gives the undithered value at a given height.
    auto skyAt = [&](int y) -> uint16_t {
        int k = ((y - yStart) * 255) / (bandH > 1 ? bandH - 1 : 1);
        if (k < 0) k = 0;
        if (k > 255) k = 255;
        return blend(skyTop, skyLow, (uint16_t)k);
    };

    // Aurora, over the stars and under everything solid. It wants a dark
    // clear sky: it fades out as dawn comes up and as the weather closes
    // in, because an aurora through a blizzard is neither.
    {
        const float au = (1.0f - dawn) * (1.0f - inten * 0.85f)
                       * (0.45f + 0.55f * sinf((float)now / 41000.0f));
        if (au > 0.05f) snowAurora(t, w, yStart, bandH, now, au, skyTop, skyLow);
    }

    // Stars: 34, at three brightnesses, and they twinkle. There were 14
    // and they never moved. Cost is 34 drawPixel, which is nothing.
    {
        const float vis = (1.0f - inten) * (1.0f - dawn);
        for (uint8_t i = 0; i < 34; i++) {
            uint32_t h = (uint32_t)(i + 1) * 2654435761u;
            h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
            const int sx = (int)(h % (uint32_t)w);
            const int sy = yStart + 3 + (int)((h >> 11) % 52u);
            if (sy >= ridgeY - 4) continue;
            // Each star twinkles on its own period, or it reads as one
            // flashing sheet rather than as a sky.
            const float tw = 0.45f + 0.55f * sinf((float)now / (620.0f + (float)(h % 900u))
                                                  + (float)(h % 628u) * 0.01f);
            const uint16_t c = blend(skyAt(sy), WHITE, (uint16_t)(230.0f * vis * tw));
            t.drawPixel(sx, sy, c);
            if ((h & 7u) == 0) { t.drawPixel(sx + 1, sy, c); t.drawPixel(sx, sy + 1, c); }
        }
    }

    // Three cloud banks drifting at different speeds, lit along their
    // undersides. Red and green carry the underlight, and those are the
    // two channels with eight levels -- this is the sort of thing the
    // palette is actually good at, unlike a blue ramp.
    // Two, not three, and built as a stepped silhouette rather than a
    // bar. At nine pixels tall they were the same shape as the dither's
    // own row texture and simply added to the streaking instead of
    // reading as cloud -- a cloud needs a lumpy edge more than it needs
    // shading.
    for (uint8_t c = 0; c < 2; c++) {
        const float sp = 0.0035f + (float)c * 0.0030f;
        const int   cy = yStart + 11 + c * 21;
        const int   cw2 = 78 + (int)c * 22;
        const int   cx = (int)(fmodf((float)now * sp + (float)c * 240.0f,
                                     (float)(w + 220))) - 110;
        if (cx < -cw2 || cx > w + cw2) continue;
        const uint16_t sk   = skyAt(cy);
        const uint16_t body = blend(sk, BLACK, 78);
        const uint16_t topL = blend(sk, WHITE, 34);
        // Five stacked runs of different widths and offsets: the ragged
        // profile is what says cloud at this size.
        static const int8_t LW[5] = { 46, 74, 100, 84, 58 };
        static const int8_t LO[5] = { -6,  4,   0, -8,  6 };
        for (uint8_t r = 0; r < 5; r++) {
            const int rw = (cw2 * LW[r]) / 100;
            t.fillRect(cx - rw / 2 + LO[r], cy + r * 3, rw, 4,
                       (r == 0) ? topL : body);
        }
        // Lit underside, warming as dawn comes up.
        t.fillRect(cx - (cw2 * 58) / 200 + 6, cy + 15, (cw2 * 58) / 100, 2,
                   blend(sk, t.color565(255, (uint8_t)(206 - dawn * 60.0f), 150), 105));
    }

    // One satellite, crossing steadily and blinking. A surveillance
    // detector quietly tracking something overhead is about nine pixels
    // of work and the most on-the-nose thing in the whole project.
    {
        const float sp = fmodf((float)now / 26000.0f, 1.0f);
        if (sp < 0.80f && dawn < 0.5f) {
            const int sx = (int)(sp * (float)w * 1.25f) - 20;
            const int sy = yStart + 8 + (int)(sp * 30.0f);
            if (sx >= 0 && sx < w) {
                const bool on = ((now / 430u) & 1u) == 0;
                t.drawPixel(sx, sy, blend(skyAt(sy), WHITE, on ? 255 : 130));
                if (on) t.drawPixel(sx, sy - 1, blend(skyAt(sy), WHITE, 90));
            }
        }
    }

    // ---- moon, with a real glow --------------------------------------
    // No alpha on this panel, so the halo is three rings blended toward
    // the sky rather than one soft gradient. Sets as dawn comes up.
    if (dawn < 0.92f) {
        const int mx = (int)(w * 0.16f), my = yStart + 30 + (int)(dawn * 46.0f);
        const uint16_t moon = blend((uint16_t)0xEF9F, skyTop, (uint16_t)(dawn * 200.0f));
        // Halo blended against the sky AT THE MOON'S HEIGHT, not against
        // skyTop. Using skyTop drew a disc darker than its surroundings
        // -- a hole in the sky rather than a glow, because the gradient
        // has already lightened by the time it gets down here.
        const uint16_t skyHere = blend(skyTop, skyLow,
                                       (uint16_t)((my - yStart) * 255 / (bandH > 0 ? bandH : 1)));
        // No halo. Three attempts at one, all wrong for the same
        // underlying reason: a glow spans fifty-odd rows of a vertical
        // gradient, so ANY approximation built from a single sky sample
        // is too dark at one end and too light at the other, and reads
        // as a disc cut out of the sky. Per-ring sampling does not help
        // -- a circle itself spans many rows. It needs real alpha, which
        // this panel does not have, so the moon gets a crisp rim instead
        // and the sky behind it is left alone.
        t.fillCircle(mx, my, 15, moon);
        // Maria first -- big soft dark seas, overlapping so the edges are
        // irregular rather than three obvious circles.
        const uint16_t mare = blend(moon, skyHere, 74);
        t.fillCircle(mx - 5, my - 4, 5, mare);
        t.fillCircle(mx - 1, my - 7, 3, mare);
        t.fillCircle(mx + 4, my + 3, 4, mare);
        t.fillCircle(mx + 1, my + 6, 3, mare);
        t.fillCircle(mx - 7, my + 3, 2, mare);
        // Craters: a darker floor with a lit rim on the sunward side,
        // which is what actually makes a disc read as cratered rather
        // than as a blotchy circle.
        const uint16_t pit = blend(moon, skyHere, 120);
        const uint16_t rim = blend(moon, WHITE, 90);
        static const int8_t CR[5][3] = { {6,-6,3}, {-8,-1,2}, {2,-2,2}, {8,6,2}, {-3,8,2} };
        for (uint8_t i = 0; i < 5; i++) {
            t.fillCircle(mx + CR[i][0], my + CR[i][1], CR[i][2], pit);
            t.fillCircle(mx + CR[i][0] - 1, my + CR[i][1] - 1, CR[i][2] - 1, rim);
        }
        // Limb shading down the trailing edge so it reads as a sphere.
        t.drawCircle(mx, my, 15, blend(moon, skyHere, 60));
        t.drawCircle(mx, my, 14, blend(moon, skyHere, 30));
    }

    // ---- far plane: ridge, then small trees on it --------------------
    const uint16_t haze = skyLow;
    // Distant snow stays SNOW. This blended 120/256 toward the sky, which
    // is unobjectionable at night and turns the whole far slope PINK the
    // moment dawn warms the horizon. Snow takes a little of the light but
    // it does not become the light, so the haze is weaker and is pulled
    // most of the way to white before it is mixed in.
    const uint16_t farSnow = blend((uint16_t)0xC6BD,
                                   blend(haze, WHITE, 160), 70);
    t.fillRect(0, ridgeY, w, yBot - ridgeY, farSnow);
    // The lodge sits ON the ridge line and travels with the far plane, so
    // it obeys the same parallax rule as everything else: small, high,
    // and slow. It is off screen for most of a couple of minutes, which
    // is what makes it read as a landmark rather than as scenery.
    {
        const int lx = (int)s_lodgeX;
        if (lx > -40 && lx < w + 40) {
            snowLodge(t, lx, ridgeY + 2, now, dawn, haze);
            publishLodge(lx, ridgeY + 2, now);
        }
    }
    if (step) for (uint8_t i = 0; i < TREE_FAR; i++) {
        s_far[i].x -= WORLD_SPD * PL_FAR * ds;
        if (s_far[i].x < -20.0f) { s_far[i].x = (float)(w + 18); s_far[i].a = (uint8_t)random(18, 28); }
    }
    for (uint8_t i = 0; i < TREE_FAR; i++)
        snowPine(t, (int)s_far[i].x, ridgeY + 2, (int)s_far[i].a, inten > 0.4f, haze, 150,
                 wind * 1.1f, 0);

    // ---- the slope ---------------------------------------------------
    const uint16_t snowLit = blend(WHITE, VAPOR_BLUE, (uint16_t)(16 + inten * 26.0f));
    const uint16_t snowDim = blend(snowLit, VAPOR_BLUE, 74);
    const uint16_t trackC  = blend(snowDim, (uint16_t)0x7D19, 150);
    const int colW = (w + SNOW_COLS - 1) / SNOW_COLS;
    for (uint8_t i = 0; i < SNOW_COLS; i++) {
        const int x0 = i * w / SNOW_COLS, gy = groundAt(x0 + colW / 2);
        if (gy >= yBot) continue;
        t.fillRect(x0, gy, colW, 3, snowLit);
        if (yBot - gy > 3) t.fillRect(x0, gy + 3, colW, yBot - gy - 3, snowDim);
        if (s_trackD[i]) t.fillRect(x0, gy + 4, colW, 2, trackC);
    }
    // The hill's layout stops at the counters, but the snow runs on under
    // them to the bottom of the band: the numbers have dark plates of their
    // own now, so they read on snow.
    if (yEnd > yBot) t.fillRect(0, yBot, w, yEnd - yBot, snowDim);

    // ---- action plane: props, then trees -----------------------------
    if (step) {
        for (uint8_t i = 0; i < PROP_N; i++) {
            s_prop[i].x -= WORLD_SPD * PL_ACT * ds;
            if (s_prop[i].x < -30.0f) { s_prop[i].x = (float)(w + 28); s_prop[i].b = (uint8_t)random(0, 3); }
        }
        for (uint8_t i = 0; i < TREE_ACT; i++) {
            s_act[i].x -= WORLD_SPD * PL_ACT * ds;
            if (s_act[i].x < -34.0f) {
                s_act[i].x = (float)(w + 32);
                s_act[i].a = (uint8_t)random(52, 70);
                s_act[i].b = (uint8_t)random(0, 60);
            }
            // Snow load. Each tree catches at its own rate, so they never
            // whiten together, and a loaded one sheds the lot at once --
            // which is what actually happens, and reads far better than
            // fading back down would.
            int ld = (int)s_act[i].b + (int)(inten * 1.7f * ds);
            if (ld > 232 && random(0, 100) < 3) ld = (int)random(0, 40);   // dumps
            if (inten < 0.2f) ld -= (int)(0.6f * ds);                      // slow melt
            s_act[i].b = (uint8_t)(ld < 0 ? 0 : (ld > 255 ? 255 : ld));
        }
        s_lodgeX -= WORLD_SPD * PL_FAR * ds;
        if (s_lodgeX < -60.0f) {
            s_lodgeX = (float)(w + 90 + random(0, 900));
            s_lodgeKnocks = 0;          // a fresh lodge, and a fresh count
        }
        s_nearX -= WORLD_SPD * PL_NEAR * ds;
        if (s_nearX < -60.0f) s_nearX = (float)(w + 60 + random(0, 700));
        // The igloo goes by on the slope about every half minute, so nobody
        // waits long for a knock -- and less often once he's yours.
        s_iglooX -= WORLD_SPD * PL_ACT * ds;
        if (s_iglooX < -40.0f) {
            s_iglooX = Potsy::meatyUnlocked() ? (float)(w + 200 + random(0, 1400)) : (float)(w + 60 + random(0, 240));
            s_iglooKnocks = 0;          // a fresh igloo, and a fresh count
        }
    }
    for (uint8_t i = 0; i < PROP_N; i++) {
        const int px = (int)s_prop[i].x;
        if (px < -30 || px > w + 30) continue;
        const int gy = groundAt(px) + 2;
        if (s_prop[i].b == 0) {
            t.fillRect(px - 7, gy - 8, 15, 8, (uint16_t)0x5B4E);
            t.fillRect(px - 5, gy - 10, 9, 3, (uint16_t)0x7C52);
        } else if (s_prop[i].b == 1) {
            t.fillRect(px - 4, gy - 8, 9, 8, (uint16_t)0x61E3);
            t.fillRect(px - 4, gy - 9, 9, 2, (uint16_t)0x82C5);
        } else {
            // A jump. Wedge rising to the right, because that is the way
            // he is going -- a ramp facing the wrong way is a wall.
            for (int k = 0; k < 14; k++)
                t.fillRect(px - 7 + k, gy - 1 - k, 1, k + 2, snowLit);
            t.fillRect(px + 5, gy - 15, 3, 3, snowDim);
        }
    }
    {
        const int ix = (int)s_iglooX;
        if (ix > -30 && ix < w + 30) {
            const int gy = groundAt(ix) + 2;
            snowIgloo(t, ix, gy, now, snowLit, snowDim);
            s_iglooHitX = ix; s_iglooHitY = gy; s_iglooAt = now;
        }
    }
    for (uint8_t i = 0; i < TREE_ACT; i++) {
        const int px = (int)s_act[i].x;
        if (px < -34 || px > w + 34) continue;
        snowPine(t, px, groundAt(px) + 2, (int)s_act[i].a, inten > 0.4f, haze, 30,
                 wind * 3.4f, s_act[i].b);
    }

    // The gondola line is gone. It went from five small cabins to two
    // large ones with passengers inside, and at every size in between it
    // read as a separate scene happening above the hill rather than as
    // part of it -- a horizontal thing crossing a screen whose whole
    // subject is a slope running the other way. The sky carries weather,
    // stars and a moon, and that is enough for it to do.

    // ---- the riders --------------------------------------------------
    if (step) {
        for (uint8_t k = 0; k < RIDER_N; k++) {
            Rider& r = s_rid[k];
            if (!r.live) {
                if (now >= r.next) {
                    r.live = true; r.x = -26.0f; r.air = 0.0f; r.vy = 0.0f; r.trick = 0;
                    r.crashAt = 0; r.say = nullptr; r.sayTil = 0;
                    // Re-rolled on every run, so the mix keeps changing
                    // instead of the same one always being the boarder.
                    r.kind = (uint8_t)((random(0, 100) < 40) ? 1 : 0);
                    r.var  = (uint8_t)random(0, 3);
                }
                continue;
            }
            // A board runs a shade slower than skis, and each rider has
            // his own pace on top of that. It is a small thing and it is
            // the whole difference between three riders and one rider
            // drawn three times.
            // Down in the snow: he does not move at all, which is the
            // point of it. The bubble comes up once the tumble is over.
            if (r.crashAt) {
                const uint32_t ca = now - r.crashAt;
                if (ca > CRASH_TUMBLE && !r.say) {
                    r.say    = CRASH_SAY[random(0, 8)];
                    r.sayTil = now + CRASH_HOLD - CRASH_TUMBLE + 200u;
                }
                if (ca > CRASH_TUMBLE + CRASH_HOLD) { r.crashAt = 0; r.say = nullptr; }
                continue;                       // no movement, no jumps, no carving
            }
            const float wasX = r.x;             // for the crossing test below
            r.x += ((r.kind ? 0.70f : 0.82f) + (float)k * 0.06f) * ds;
            if (r.air > 0.0f || r.vy != 0.0f) {
                r.vy  += 0.105f * ds;
                r.air -= r.vy * ds;
                // A spin or a flip advances through its four frames while
                // he is off the ground.
                if (r.trick >= 3) r.trick = (uint8_t)(3 + (((int)(r.air) / 7) & 3));
                if (r.air <= 0.0f) {
                    // Touchdown. One landing in four goes wrong, and the
                    // harder the trick the likelier that is -- a spin has
                    // him facing the wrong way when the snow arrives.
                    const long odds = (r.trick >= 3) ? 34 : 20;
                    r.air = 0.0f; r.vy = 0.0f;
                    if (random(0, 100) < odds) {
                        r.crashAt = now;
                        r.say = nullptr;
                        s_birdAt = now;                 // the birds go again
                        s_birdX  = r.x;
                        s_birdY  = (float)(groundAt((int)r.x) - 26);
                    }
                    r.trick = 0;
                }
            } else {
                for (uint8_t i = 0; i < PROP_N; i++) {
                    if (s_prop[i].b != 2) continue;
                    // A CROSSING test, not a proximity one. The ramp moves
                    // left while he moves right, so they close at about
                    // 3px a frame at 22fps -- and on a long frame, where
                    // ds is clamped at 12.5, at fourteen. A +/-3px window
                    // gets stepped clean over and the jump silently never
                    // happens, which is exactly what it was doing.
                    const float px = s_prop[i].x;
                    if (wasX <= px && r.x >= px - 1.0f) {
                        // Big launch, light gravity: eight frames of air
                        // is not long enough to read a trick at all.
                        r.vy = -3.4f; r.air = 0.1f;
                        r.trick = (uint8_t)random(1, 4);   // grab, method or spin
                        s_birdAt = now;                    // startles the birds
                        s_birdX  = r.x;
                        s_birdY  = (float)(groundAt((int)r.x) - 30);
                        break;
                    }
                }
            }
            // Carving cuts a track into the bank wherever he actually is.
            const int c = (int)r.x * SNOW_COLS / (w > 0 ? w : 1);
            if (c >= 0 && c < SNOW_COLS && r.air < 2.0f) s_trackD[c] = 26;
            if (r.x > (float)w + 28.0f) {
                r.live = false;
                r.next = now + (uint32_t)random(5000, 15000);
                if (s_chaseTgt == (int8_t)k) s_chaseTgt = -1;   // he got away
            }
        }
    }
    // Tracks cut this frame: the bank was painted before the riders stepped,
    // so lay down the fresh cuts now (before the riders) so one frame already
    // shows its own track. Without this the banded cache (one draw per frame)
    // and a single-pass board disagree by the new cuts for a frame.
    for (uint8_t i = 0; i < SNOW_COLS; i++) {
        if (!s_trackD[i]) continue;
        const int x0 = i * w / SNOW_COLS, gy = groundAt(x0 + colW / 2);
        if (gy < yBot) t.fillRect(x0, gy + 4, colW, 2, trackC);
    }
    for (uint8_t k = 0; k < RIDER_N; k++) {
        const Rider& r = s_rid[k];
        if (!r.live) continue;
        const int sx = (int)r.x;
        if (sx < -28 || sx > w + 28) continue;
        const int gy = groundAt(sx) - (int)r.air;
        if (r.crashAt) { snowWreck(t, sx, groundAt(sx), now - r.crashAt, r.kind, r.var); continue; }
        const float cs = sinf(r.x * 0.06f + (float)k * 1.7f);
        const int8_t carve = (cs > 0.0f) ? 1 : -1;
        // Powder first, so it comes off from BEHIND him rather than
        // spraying over his own boots.
        if (r.air < 1.0f) snowSpray(t, sx, groundAt(sx), carve, fabsf(cs), now);
        if (r.kind) snowBoarder(t, sx, gy, carve, r.trick, r.var);
        else        snowSkier  (t, sx, gy, carve, r.trick, r.var);
    }

    // ---- the chase ---------------------------------------------------
    if (step) {
        const uint32_t age = now - s_cAt;
        switch (s_cSt) {
            case ChaseSt::NONE: {
                // Dawn keeps him off the hill entirely.
                // Pick a rider: the one furthest along who still has most
                // of the hill left, so the chase has somewhere to happen.
                int8_t pick = -1;
                if (now >= s_cNext && dawn < 0.15f) {
                    for (uint8_t k = 0; k < RIDER_N; k++)
                        if (s_rid[k].live && s_rid[k].x < (float)w * 0.45f
                            && (pick < 0 || s_rid[k].x > s_rid[pick].x)) pick = (int8_t)k;
                }
                if (pick >= 0) {
                    s_chaseTgt = pick;
                    const long r = random(0, 100);
                    // Most of the time the skier gets away. The eat is the
                    // rare one, which is the only thing that makes it land.
                    s_cEnd = (r < 30) ? ChaseEnd::GIVEUP
                           : (r < 48) ? ChaseEnd::WINDED
                           : (r < 66) ? ChaseEnd::TRIP
                           : (r < 84) ? ChaseEnd::BEATEN
                                      : ChaseEnd::EAT;
                    s_cSt = ChaseSt::RUN; s_cAt = now; s_yX = s_rid[pick].x - 74.0f;
                    // He announces himself; the skier answers a beat
                    // later, from the RUN case below.
                    s_sayYetTxt = YETI_TAUNT[random(0, 6)];
                    s_sayYetTil = now + 1500u;
                    s_sayNextAt = now + 1100u;
                }
                break;
            }
            case ChaseSt::RUN: {
                if (s_chaseTgt < 0) { s_cSt = ChaseSt::LEAVE; s_cAt = now; break; }
                Rider& tg = s_rid[s_chaseTgt];
                // They trade lines the whole way down, alternating, so it
                // reads as an argument rather than as two monologues.
                if (now >= s_sayNextAt) {
                    if ((s_sayNextAt & 1u) != 0u) {
                        s_saySkiTxt = SKI_TAUNT[random(0, 6)];  s_saySkiTil = now + 1500u;
                    } else {
                        s_sayYetTxt = YETI_TAUNT[random(0, 6)]; s_sayYetTil = now + 1500u;
                    }
                    s_sayNextAt = now + (uint32_t)random(1300, 2100);
                }
                // A yeti who is going to lose runs slower the whole way,
                // rather than teleporting to a decision at the last frame.
                const bool fast = (s_cEnd == ChaseEnd::EAT || s_cEnd == ChaseEnd::TRIP
                                   || s_cEnd == ChaseEnd::BEATEN);
                s_yX += (fast ? 1.05f : 0.66f) * ds;
                if (s_cEnd == ChaseEnd::WINDED && age > 2600u) { s_cSt = ChaseSt::RESOLVE; s_cAt = now; }
                else if (!tg.live || s_yX > (float)w + 34.0f) { s_cSt = ChaseSt::LEAVE; s_cAt = now; }
                else if (fast && s_yX > tg.x - 13.0f) {
                    // ...but not while he is behind Potsy.
                    //
                    // The catch is the payoff of the whole chase, and it is
                    // one beat long. Potsy is the widest opaque thing on
                    // this screen and he is drawn after the background, so a
                    // catch that lands in his x range happens entirely out of
                    // sight -- the yeti goes in one side and comes out the
                    // other holding somebody, with nothing in between.
                    //
                    // Deferring rather than cancelling: the condition above
                    // stays true, so the moment he clears Potsy it fires on
                    // the very next frame. He keeps closing in the meantime,
                    // which reads as him hanging on rather than as a pause.
                    // If the rider makes it off screen first the chase ends
                    // the way it always did, one branch up.
                    int sqCx = 0, sqHalf = 0, sqTop = 0, sqBot = 0;
                    const bool behindHim =
                        Potsy::lastFootprint(sqCx, sqHalf, sqTop, sqBot) &&
                        s_yX > (float)(sqCx - sqHalf - 34) &&
                        s_yX < (float)(sqCx + sqHalf);
                    if (!behindHim) {
                        if (s_cEnd == ChaseEnd::EAT) {
                            tg.live = false;
                            tg.next = now + (uint32_t)random(9000, 20000);
                            s_eatAt = now;
                        }
                        s_cSt = ChaseSt::RESOLVE; s_cAt = now;
                    }
                }
                break;
            }
            case ChaseSt::RESOLVE:
                if (age < 60u) {
                    // The punchline, and who gets it, depends on how it
                    // went. The loser generally says less.
                    switch (s_cEnd) {
                        case ChaseEnd::WINDED:
                            s_sayYetTxt = SAY_WINDED[random(0, 2)]; s_sayYetTil = now + 1800u;
                            s_saySkiTxt = nullptr; break;
                        case ChaseEnd::TRIP:
                            s_sayYetTxt = "OOF"; s_sayYetTil = now + 1500u;
                            s_saySkiTxt = "HA";  s_saySkiTil = now + 1500u; break;
                        case ChaseEnd::BEATEN:
                            s_saySkiTxt = SAY_BEATEN[random(0, 2)]; s_saySkiTil = now + 1600u;
                            s_sayYetTxt = "ow";  s_sayYetTil = now + 1600u; break;
                        case ChaseEnd::EAT:
                            // Just the grab here. The rest of it is timed
                            // against the sequence, below.
                            s_saySkiTxt = "urk"; s_saySkiTil = now + 600u;
                            s_sayYetTxt = nullptr; break;
                        default:
                            s_sayYetTxt = SAY_GIVEUP[random(0, 2)]; s_sayYetTil = now + 1600u;
                            s_saySkiTxt = nullptr; break;
                    }
                }
                // The inspection has its own two beats to speak on, so it
                // does not get everything said at the top like the others.
                if (s_cEnd == ChaseEnd::EAT) {
                    if (age >= EAT_RAISE && age < EAT_RAISE + 70u) {
                        s_sayYetTxt = EAT_LOOK_Y[random(0, 4)]; s_sayYetTil = now + 1000u;
                        s_saySkiTxt = EAT_LOOK_S[random(0, 4)]; s_saySkiTil = now + 1000u;
                    } else if (age >= EAT_TURN && age < EAT_TURN + 70u) {
                        s_sayYetTxt = EAT_BITE_Y[random(0, 4)]; s_sayYetTil = now + 1300u;
                        s_saySkiTxt = EAT_BITE_S[random(0, 4)]; s_saySkiTil = now + 800u;
                    }
                }
                if (s_cEnd == ChaseEnd::BEATEN && age < 900u) s_yX -= 0.9f * ds;   // knocked back
                if (age > (s_cEnd == ChaseEnd::EAT ? EAT_TOTAL : 1900u)) { s_cSt = ChaseSt::LEAVE; s_cAt = now; }
                break;
            case ChaseSt::LEAVE:
                s_yX -= 1.5f * ds;
                if (s_yX < -50.0f) {
                    s_cSt = ChaseSt::NONE; s_chaseTgt = -1;
                    s_cNext = now + (uint32_t)random(16000, 34000);
                }
                break;
        }
    }
    if (s_cSt != ChaseSt::NONE) {
        const int yx = (int)s_yX;
        if (yx > -34 && yx < w + 34) {
            YPose p = YPose::RUN;
            if (s_cSt == ChaseSt::RESOLVE || (s_cSt == ChaseSt::LEAVE && now - s_cAt < 400u)) {
                p = (s_cEnd == ChaseEnd::EAT)    ? YPose::EAT
                  : (s_cEnd == ChaseEnd::TRIP)   ? YPose::DOWN
                  : (s_cEnd == ChaseEnd::BEATEN) ? YPose::RECOIL
                  : (s_cEnd == ChaseEnd::WINDED) ? YPose::WINDED : YPose::RUN;
            }
            if (p == YPose::EAT) {
                // s_eatAt, not s_cAt: this pose survives the RESOLVE ->
                // LEAVE hand-over, and s_cAt restarts there.
                const uint32_t age = now - s_eatAt;
                const int bulge = (age < EAT_GULP) ? 0
                                : (age < EAT_PAT)  ? (int)(3 + (age - EAT_GULP) / 140u) : 5;
                // Where his hands are through the sequence: down at the
                // snow for the grab, up at eye level and out in front for
                // the look, then back in toward the mouth to feed him in.
                int hdx = 4, hdy = 24;
                if (age < EAT_GRAB) { hdx = 2; hdy = 24; }
                else if (age < EAT_RAISE) {
                    const uint32_t d = age - EAT_GRAB, span = EAT_RAISE - EAT_GRAB;
                    hdy = 24 - (int)(d * 16u / span);
                    hdx = 2  + (int)(d *  8u / span);
                } else if (age < EAT_TURN) { hdx = 10; hdy = 8; }
                else if (age < EAT_CHOMP) {
                    const uint32_t d = age - EAT_TURN, span = EAT_CHOMP - EAT_TURN;
                    hdx = 10 - (int)(d * 9u / span);
                    hdy = 8  - (int)(d * 6u / span);
                } else { hdx = 1; hdy = 2; }
                // The mouth stays SHUT until he has made his mind up. Using
                // the EAT pose the whole way through had him examining the
                // rider with his jaw already hanging open, which gives the
                // ending away and wastes the pause.
                const YPose face = (age < EAT_TURN) ? YPose::RUN
                                 : ((age < EAT_GULP) ? YPose::EAT : YPose::RUN);
                const bool hold = (age < EAT_CHOMP);
                // A slight lean in while he is looking. Curiosity, and it
                // stops the held beat being completely static.
                snowYeti(t, yx, groundAt(yx), now, face, bulge, hold, hdx, hdy);
                const uint8_t vk = (s_chaseTgt >= 0) ? s_rid[s_chaseTgt].kind : 0;
                const uint8_t vv = (s_chaseTgt >= 0) ? s_rid[s_chaseTgt].var  : 0;
                snowVictim(t, yx, groundAt(yx), age, now, vk, vv);
                if (age >= EAT_GULP) {
                    // A hand on the belly. One rectangle, and it lands.
                    const int py = groundAt(yx) - 26 + (int)(sinf((float)now / 110.0f) * 2.0f);
                    t.fillRect(yx - 3, py, 8, 4, (uint16_t)0xEF7E);
                }
            } else {
                snowYeti(t, yx, groundAt(yx), now, p);
            }
            // The skier turns and swings for himself.
            if (p == YPose::RECOIL && s_chaseTgt >= 0 && s_rid[s_chaseTgt].live) {
                const int sx = (int)s_rid[s_chaseTgt].x;
                t.drawLine(sx + 4, groundAt(sx) - 22, yx - 8, groundAt(yx) - 30,
                           (uint16_t)0x3A09);
            }
        }
    }

    // ---- what they are shouting at each other ------------------------
    // After both of them, so a bubble is never behind a body -- and
    // before the foreground tree, so it can still be occluded by it.
    // Crash bubbles first: they belong to a specific rider rather than to
    // the chase, and one of them can be up while a chase is running
    // somewhere else on the hill.
    for (uint8_t k = 0; k < RIDER_N; k++) {
        const Rider& r = s_rid[k];
        if (!r.live || !r.say || now >= r.sayTil) continue;
        const int sx = (int)r.x;
        if (sx > 8 && sx < w - 8) snowSay(t, sx, groundAt(sx) - 22, r.say);
    }
    // During the eat the rider is in the yeti's HANDS, so his bubble
    // cannot come from where he was standing -- and he is not live any
    // more either, which is what used to silence him entirely for the
    // one sequence where he has the best lines.
    const bool eating = (s_cSt == ChaseSt::RESOLVE && s_cEnd == ChaseEnd::EAT);
    if (s_saySkiTxt && now < s_saySkiTil) {
        int sx = -100, sy = 0;
        if (eating) { sx = (int)s_yX + 20; sy = groundAt((int)s_yX) - 62; }
        else if (s_chaseTgt >= 0 && s_rid[s_chaseTgt].live) {
            sx = (int)s_rid[s_chaseTgt].x; sy = groundAt(sx) - 34;
        }
        if (sx > 10 && sx < w - 10) snowSay(t, sx, sy, s_saySkiTxt);
    }
    if (s_sayYetTxt && now < s_sayYetTil && s_cSt != ChaseSt::NONE) {
        const int yx = (int)s_yX;
        // Pushed left and up during the eat so the two bubbles do not
        // land on top of each other while they are both at the yeti.
        const int bx = eating ? yx - 18 : yx;
        const int by = groundAt(yx) - (eating ? 78 : 56);
        if (bx > 10 && bx < w - 10) snowSay(t, bx, by, s_sayYetTxt);
    }

    // ---- near plane: one big tree, fast, low -------------------------
    {
        const int px = (int)s_nearX;
        if (px > -60 && px < w + 60)
            snowPine(t, px, yBot + 6, 96, inten > 0.4f, haze, 0, wind * 5.0f, 190);
    }

    // ---- wildlife ----------------------------------------------------
    if (step) {
        // The dog runs with the skier if he is close, otherwise trots.
        bool alongside = false;
        for (uint8_t k = 0; k < RIDER_N; k++)
            if (s_rid[k].live && fabsf(s_rid[k].x - s_dogX) < 46.0f) alongside = true;
        s_dogX += (alongside ? 0.80f : 0.30f) * ds;
        if (s_dogX > (float)w + 34.0f) s_dogX = -34.0f - (float)random(0, 1500);
        // The hare wants nothing to do with any of this.
        s_hareX -= ((s_cSt != ChaseSt::NONE) ? 1.7f : 0.55f) * ds;
        if (s_hareX < -30.0f) s_hareX = (float)w + 30.0f + (float)random(0, 2200);
    }
    if (s_dogX > -24.0f && s_dogX < (float)w + 24.0f) {
        const int dx = (int)s_dogX, dy = groundAt(dx);
        const uint16_t dog = (uint16_t)0xB385, dogD = (uint16_t)0x8263;
        const int gait = (int)(sinf((float)now / 95.0f) * 2.0f);
        t.fillRect(dx - 8, dy - 10, 15, 7, dog);
        t.fillRect(dx + 5, dy - 15, 8, 7, dog);              // head
        t.fillRect(dx + 11, dy - 16, 3, 4, dogD);            // ear
        t.fillRect(dx + 12, dy - 11, 3, 2, (uint16_t)0x28E3);
        t.fillRect(dx - 11, dy - 13, 4, 5, dogD);            // tail, up
        t.fillRect(dx - 6, dy - 4 + gait, 3, 4, dogD);
        t.fillRect(dx + 2, dy - 4 - gait, 3, 4, dogD);
    }
    if (s_hareX > -22.0f && s_hareX < (float)w + 22.0f) {
        const int hx = (int)s_hareX;
        const int hop = (int)(fabsf(sinf((float)now / 120.0f))
                              * ((s_cSt != ChaseSt::NONE) ? 9.0f : 4.0f));
        const int hy2 = groundAt(hx) - hop;
        t.fillRect(hx - 5, hy2 - 6, 10, 5, WHITE);
        t.fillRect(hx + 4, hy2 - 9, 5, 5, WHITE);            // head
        t.fillRect(hx + 6, hy2 - 14, 2, 6, WHITE);           // ears, laid back
        t.fillRect(hx + 3, hy2 - 14, 2, 6, WHITE);
        t.fillRect(hx - 6, hy2 - 3, 3, 3, WHITE);            // scut
        t.fillRect(hx + 7, hy2 - 8, 2, 2, (uint16_t)0xB1E7);
    }
    if (s_birdAt && now - s_birdAt < 2600u) {
        // Startled off a pine by the jump. They climb and scatter.
        const float ba = (float)(now - s_birdAt) / 2600.0f;
        for (uint8_t i = 0; i < 5; i++) {
            const int bx = (int)(s_birdX + ba * (28.0f + (float)i * 13.0f));
            const int by = (int)(s_birdY - ba * (30.0f + (float)i * 6.0f)
                                 + sinf((float)now / 90.0f + (float)i) * 3.0f);
            if (bx < -6 || bx > w + 6 || by < yStart) continue;
            const uint16_t bc = blend(skyLow, BLACK, (uint16_t)(190 * (1.0f - ba)));
            const int flap = (((now / 110) + i) & 1) ? 1 : -1;
            t.fillRect(bx - 3, by, 3, 1, bc);
            t.fillRect(bx + 1, by, 3, 1, bc);
            t.fillRect(bx - 3, by - flap, 2, 1, bc);
            t.fillRect(bx + 2, by - flap, 2, 1, bc);
        }
    } else if (s_birdAt && now - s_birdAt >= 2600u) {
        if (step) s_birdAt = 0;
    }

    // ---- snow --------------------------------------------------------
    const uint8_t live = (uint8_t)(SNOW_N * (0.18f + 0.82f * inten));
    for (uint8_t i = 0; i < live; i++) {
        SnowFlake& f = s_flk[i];
        const uint8_t L = f.layer;
        if (step) {
            const float sp = (L == 0) ? 1.7f : (L == 1) ? 1.05f : 0.6f;
            f.y += sp * (0.55f + inten * 1.5f) * ds;
            f.x += wind * (1.5f + (float)(2 - L) * 0.5f) * (0.4f + inten) * ds;
            if (f.y > (float)yBot) { f.y = (float)yStart; f.x = (float)random(0, w); }
            if (f.x < -3.0f) f.x = (float)(w + 2); else if (f.x > (float)(w + 3)) f.x = -2.0f;
        }
        const uint16_t c = blend(skyLow, WHITE, (uint16_t)(L == 0 ? 235 : L == 1 ? 165 : 105));
        if (L == 0) t.fillRect((int)f.x, (int)f.y, 2, 2 + (int)(fabsf(wind) * 3.0f), c);
        else        t.drawPixel((int)f.x, (int)f.y, c);
    }
#endif
}

// The RF spectrum screen, rebuilt as a run down a corridor of mainframe towers
// -- the Gibson from Hackers, which is also what the original demo page throws up
// when you type "hack the planet" into its terminal. That version rotates a
// field of 120 gradient-filled buildings and smears the frame with a
// translucent black rect every tick. Two of those three things are affordable
// here.
//
// What makes it cheap at all is that a tower is a BILLBOARD: positioned in 3D
// and scaled by depth, but drawn as an axis-aligned rectangle. A whole building
// is two fillRects and three fast lines. Perspective side faces would mean
// diagonals per tower, and filled ones would mean a polygon scanline per tower.
//
// Two things that look like obvious wins are traps on this panel:
//
//   * Fading distant towers by dimming them. RGB332 gives red and green eight
//     levels and blue four, so anything under roughly 15% brightness quantises
//     to black -- a "subtle" far tower is not subtle, it is absent. Distance is
//     carried by the SHADE tone of each tower's own hue instead.
//
//   * The motion-blur trail, which is most of why the browser version glows.
//     That is an alpha blend over every pixel, and with no readable framebuffer
//     it costs a read-modify-write round trip each -- the same cliff that killed
//     the per-pixel dim on the starfield. Left out rather than faked badly.
//
// The trace across the middle is not decoration: x maps across WiFi channels
// 1-13 and its height is that channel's live activity, so real traffic deforms
// it. The slow wander underneath is what keeps the screen alive when nothing is
// on the air, which is nearly always. It is white because the towers own every
// other bright colour on screen -- a green trace disappeared into the green
// buildings, and the instrument has to stay separable from the scenery.
static const char* const GIB_FEED[] = {
    "ACCESS GRANTED",   "GIBSON MAINFRAME", "ELLINGSON MINERAL", "ZERO COOL ONLINE",
    "ACID BURN ONLINE", "TRACING... FAILED", "WORM DEPLOYED",    "UPLINK: ACTIVE",
    "DA VINCI VIRUS",   "COOKIE: YOURS",     "GARBAGE FILE LIVE", "THE PLAGUE SEEN"
};
static const uint8_t  GIB_FEED_N = 12;

static const uint8_t  GIB_N    = 28;      // towers in the ring
static_assert(GIB_N % 2 == 0, "towers alternate walls by index parity");
static const uint16_t GIB_SPAN = 1500;    // depth the ring wraps over
static const float    GIB_NEAR = 190.0f;  // reference depth: sizes below are quoted here
static const float    GIB_PASS =  30.0f;  // how close a tower gets before it recycles

// ---- scene slice: THE GIBSON (SPECTRUM) ------------------------------
static const uint8_t  GIB_CITY = 16;      // slots for the still rear skyline
static const float    GIB_CAMY =  70.0f;  // camera height above the floor
static const float    GIB_SPEED =  0.20f; // world units per millisecond

// -DSQW_GIB_PROFILE=1 (bench): microseconds per part of the Gibson, and of
// its sky, every 32 frames on the console.
#if SQW_GIB_PROFILE
static uint32_t s_gp[8], s_gpN = 0, s_gpAt = 0;
#define GP_MARK(i) do { const uint32_t _m = micros(); s_gp[i] += _m - s_gpAt; s_gpAt = _m; } while (0)
static uint32_t s_gs[6], s_gsAt = 0;
#define GS_MARK(i) do { const uint32_t _m = micros(); s_gs[i] += _m - s_gsAt; s_gsAt = _m; } while (0)
#else
#define GP_MARK(i) do {} while (0)
#define GS_MARK(i) do {} while (0)
#endif
namespace bgst_gib {
// xf/wf are thousandths of the panel width and hf thousandths of the band
// height, measured at closest approach.
struct Tw { int16_t xf; uint16_t wf, hf, z0; uint8_t hue; };
struct CityB { uint16_t xf, wf, hf; uint8_t hue, tone; };
struct State {
    Tw       tw[GIB_N] = {};
    bool     inited = false;
    uint32_t lastMs = 0;
    float    flyZ   = 0.0f;
    uint32_t lockAt = 0, lockFirst = 0, lockMac = 0;
    int8_t   lockIdx  = -1;
    DetectionType lockType = DetectionType::UNKNOWN;
    CityB    city[GIB_CITY] = {};
    uint8_t  cityN   = 0;
    bool     cityGen = false;
    uint8_t  peak[14] = {0};
    uint32_t peakAt = 0;
};
}  // namespace bgst_gib

void drawGibson(TFT_eSPI& t, uint32_t now, int yStart, int yEnd,
                const DetectionEngine& eng) {
#if SQW_GIB_PROFILE
    s_gpAt = micros();
#endif
    bgst_gib::State& bgS = bgState<bgst_gib::State>(BGS_GIBSON);
    const int w = t.width();
    if (yEnd - yStart < 48) return;

    // CLEAR paints its counter block on top of this band afterwards, so
    // anything laid out against yEnd ends up underneath the numbers -- the same
    // trap that had Mowin' Man mowing under the readout. The band is still
    // FILLED to yEnd so nothing shows through beside the counters.
    //
    // s_bgTextTop, not s_bgFloor: the two were the same row when this was
    // written and are not any more. Mowin' Man's trap is about where feet
    // land and this is about where text begins, and it is the second one
    // that stops the grid -- so keying it to the floor left the horizon grid
    // fading out nine pixels early with a black shelf under it.
    const int yBot = (s_bgTextTop > yStart + 40 && s_bgTextTop <= yEnd) ? s_bgTextTop : yEnd;
    const int bandH = yBot - yStart;
    if (bandH < 48) return;

    // Building colours are derived from the live palette rather than fixed
    // hex. Hardcoded constants ignored dimPaletteForOverlay() completely, which
    // left a full-brightness city glaring out from under the Settings menu
    // while every other background politely faded. Deriving them also means the
    // city follows whichever theme the user picked, like everything else here.
    //
    // In the default vaporwave palette these land on the site's own three
    // hues. CYAN and GREEN sit far enough apart to survive RGB332, which is
    // what the site's 190 and 160 did not -- those quantised to nearly the
    // same teal and left the city two-tone.
    const uint16_t face[3]  = { CYAN, VAPOR_PURPLE, GREEN };
    const uint16_t shade[3] = { blend(face[0], BG, 185),
                                blend(face[1], BG, 185),
                                blend(face[2], BG, 185) };
    const uint16_t edge[3]  = { blend(face[0], WHITE, 70),
                                blend(face[1], WHITE, 70),
                                blend(face[2], WHITE, 70) };
    const uint16_t win[3]   = { blend(face[0], WHITE, 175),
                                blend(face[1], WHITE, 175),
                                blend(face[2], WHITE, 175) };
    const uint16_t gridNear = blend(GREEN, BG,  70);
    const uint16_t gridFar  = blend(GREEN, BG, 175);
    // The trace has to stay separable from the scenery, so it is the brightest
    // thing on screen -- but derived from CYAN rather than literal white, so it
    // fades with the rest when the palette is dimmed for an overlay.
    const uint16_t traceLit = blend(CYAN, WHITE, 150);

    const int   hz     = yStart + bandH * 52 / 100;
    const float fHz    = (float)hz;
    const float floorH = (float)(yBot - 1 - hz);
    if (floorH < 10.0f) return;

    // The projection is derived from the band rather than fixed, because this
    // background is handed a different height on every screen -- CLEAR reserves
    // room for counters, LOG does not. With a constant focal length the towers
    // were composed for one of them and overflowed the others. Choosing f so
    // the nearest tower's base lands just past the bottom edge makes the whole
    // scene scale-invariant: tower sizes below are fractions of w and bandH,
    // and they hold whatever band we are given.
    const float f     = floorH * 1.15f * GIB_NEAR / GIB_CAMY;
    const float xUnit = (float)w     * GIB_NEAR / f;   // world units per screen width
    const float hUnit = (float)bandH * GIB_NEAR / f;   // world units per band height

    // ---- the corridor, laid out once ---------------------------------
    // xf/wf are thousandths of the panel width and hf thousandths of the band
    // height, measured at closest approach (bgst_gib::Tw).
    auto& tw = bgS.tw;
    auto& inited = bgS.inited;
    if (!inited) {
        for (uint8_t i = 0; i < GIB_N; i++) {
            const uint32_t r = (uint32_t)(i + 1) * 2654435761u;
            tw[i].xf  = (int16_t) (((i & 1u) ? 1 : -1) * (int)(340 + ((r >>  3) % 380)));
            tw[i].wf  = (uint16_t)( 85 + ((r >> 11) % 105));
            tw[i].hf  = (uint16_t)(520 + ((r >> 17) % 900));
            tw[i].z0  = (uint16_t)((uint32_t)i * GIB_SPAN / GIB_N);
            tw[i].hue = (uint8_t) (       (r >> 25) %  3);
        }

        // No more than two towers of the same colour in a row down either wall.
        // The hash that assigns hues is uniform, not blue-noise, so runs of four
        // and five do turn up, and a wall going solid green for a stretch reads
        // as a palette bug rather than as a city.
        //
        // Walls alternate by index parity, so "in a row on the same side" means
        // i, i+2, i+4 -- and the ring wraps, so the last tower on a side
        // neighbours the first. The pass has to close the loop, not just walk
        // it, which is why the indices are taken modulo the per-side count.
        //
        // The replacement hue comes from the tower's OWN hash rather than from
        // its position. Breaking runs with an index-parity rule removes the runs
        // and leaves a 1,1,2,2,0,0 stripe marching down the wall in their place,
        // which is a more obviously artificial artefact than the one it fixed.
        for (uint8_t side = 0; side < 2; side++) {
            const uint8_t cnt = GIB_N / 2;
            for (uint8_t pass = 0; pass < 3; pass++) {
                bool clean = true;
                for (uint8_t k = 0; k < cnt; k++) {
                    const uint8_t i0 = (uint8_t)(((k + cnt - 2) % cnt) * 2 + side);
                    const uint8_t i1 = (uint8_t)(((k + cnt - 1) % cnt) * 2 + side);
                    const uint8_t i2 = (uint8_t)(k * 2 + side);
                    if (tw[i0].hue != tw[i1].hue || tw[i1].hue != tw[i2].hue) continue;
                    const uint32_t rr = (uint32_t)(i2 + 1) * 2654435761u;
                    tw[i2].hue = (uint8_t)((tw[i1].hue + 1u + ((rr >> 9) & 1u)) % 3u);
                    clean = false;
                }
                if (clean) break;
            }
        }
        inited = true;
    }

    // Frame-rate independent flight, with the same dt clamp the starfield uses
    // so one stalled frame does not teleport the camera down the corridor.
    auto& lastMs = bgS.lastMs;
    auto& flyZ   = bgS.flyZ;
    // Advance only on the first window of a logical frame (s_animK is 0 on
    // later windows -- see draw_active_background), otherwise each band would
    // step the corridor again and the windows would disagree.
    if (s_animK > 0.0f) {
        uint32_t dt = (lastMs && now > lastMs) ? (now - lastMs) : 16u;
        if (dt > 100u) dt = 100u;
        lastMs = now;
        flyZ = fmodf(flyZ + (float)dt * GIB_SPEED, (float)GIB_SPAN);
    }

    auto depthOf = [&](uint8_t i) {
        // Recycling at the reference depth made towers pop out of existence
        // while still square in the middle of the screen. Letting them run in to
        // GIB_PASS carries them past the camera instead: the projection throws
        // them sideways far faster than it grows them, so they slide off the
        // edge of the panel and are long gone by the time the ring wraps.
        return fmodf((float)tw[i].z0 - flyZ + (float)GIB_SPAN, (float)GIB_SPAN) + GIB_PASS;
    };
    auto groundY = [&](float z) { return fHz + GIB_CAMY * f / z; };

    // ---- what the corridor is reacting to ----------------------------
    // A lock arms when a genuinely new entry reaches the front of the log.
    // lastSeen ticks on every repeat hit of the same device, so keying off that
    // would re-arm every few hundred ms for as long as something sat in range;
    // firstSeen plus the MAC is what separates "a new thing" from "that thing
    // again".
    static const uint32_t LOCK_MS = 4200;
    auto& lockAt = bgS.lockAt; auto& lockFirst = bgS.lockFirst; auto& lockMac = bgS.lockMac;
    auto& lockIdx  = bgS.lockIdx;
    auto& lockType = bgS.lockType;

    if (eng.logCount()) {
        const Detection* d = eng.logAt(0);
        // Not a row the black box brought back: that is last night's news,
        // and the corridor would lock onto it at every boot.
        if (d && !d->restored) {
            const uint32_t mac4 = ((uint32_t)d->mac[2] << 24) | ((uint32_t)d->mac[3] << 16)
                                | ((uint32_t)d->mac[4] <<  8) |  (uint32_t)d->mac[5];
            if (mac4 != lockMac || d->firstSeen != lockFirst) {
                lockMac   = mac4;
                lockFirst = d->firstSeen;
                lockType  = d->type;
                lockAt    = now ? now : 1u;
                // The target is chosen once, here, so the lock stays on one
                // building for the whole hold. Re-picking the nearest tower
                // every frame would make it hop forward as the city moves,
                // which reads as a glitch rather than as a lock.
                // Not the nearest tower -- the one that will ARRIVE. Picking
                // the closest looked right in a still frame and was wrong in
                // motion: it swept past the camera inside the first second of a
                // four-second hold and spent the rest of the lock as a speck in
                // the distance. Targeting the building one hold-length away
                // instead means it grows the whole time it is lit and fills the
                // screen just as the lock lets go.
                const float want = GIB_NEAR * 0.6f + (float)LOCK_MS * GIB_SPEED;
                float best = 1e9f; int bi = -1;
                for (uint8_t i = 0; i < GIB_N; i++) {
                    const float d = fabsf(depthOf(i) - want);
                    if (d < best) { best = d; bi = i; }
                }
                lockIdx = (int8_t)bi;
            }
        }
    }
    const bool     locked  = lockAt && (now - lockAt) < LOCK_MS;
    const float    lockK   = locked ? (float)(now - lockAt) / (float)LOCK_MS : 1.0f;
    const float    lockA   = 1.0f - lockK * 0.7f;
    const uint16_t lockCol = colorFor(lockType);

    GP_MARK(0);
#if SQW_GIB_PROFILE
    s_gsAt = micros();
#endif
    // ---- night sky ---------------------------------------------------
    t.fillRect(0, yStart, w, yEnd - yStart, BG);
    {
        // One deliberate band, not a gradient: with two bits of blue there is no
        // smooth ramp to be had, and a ramp bands anyway at whatever heights the
        // quantiser picks. Better to choose the band.
        //
        // The blend weights here look heavy-handed and are not. Measured, the
        // first attempt at this -- a tasteful 29% -- landed on (0,36,0): the
        // blue channel quantised away completely and a dark blue horizon came
        // out dark GREEN, competing with the floor grid instead of sitting
        // behind it. Blue has four levels on this panel and needs a component
        // of at least 64 to register at all, so a colour that is meant to read
        // as blue has to be chosen by where it lands, not by how restrained the
        // number looks.
        const int glowH = bandH / 8 + 2;
        if (hz - glowH >= yStart)
            t.fillRect(0, hz - glowH, w, glowH, blend(BG, VAPOR_PURPLE, 110));

        // Stars sit at infinity, so they do not travel with the corridor --
        // only twinkle. Anything that scrolls up here would read as the sky
        // being closer than the city, which is the one thing it cannot be.
        const uint16_t starA = traceLit, starB = blend(traceLit, BG, 130);
        const int skyH = hz - yStart - 3;
        if (skyH > 6) {
            for (uint8_t i = 0; i < 44; i++) {
                const uint32_t r = (uint32_t)(i + 7) * 1103515245u;
                const uint8_t  k = (uint8_t)(r & 7u);
                if (k == 7u && ((now / (700u + ((r >> 5) % 900u))) & 1u) == 0u) continue;
                t.drawPixel((int)((r >> 8) % (uint32_t)w),
                            yStart + 1 + (int)((r >> 17) % (uint32_t)skyH),
                            (k > 5u) ? starA : starB);
            }
        }

        // The moon. It sits behind the skyline and behind the corridor, so it
        // is routinely half-eclipsed by whatever passes in front of it -- which
        // is most of what sells it as being far away rather than as a circle
        // stuck on the glass. It also gives the sky glow band something to be
        // the glow of.
        const int  mr = (hz - yStart) / 5;
        const int  mx = w * 3 / 4 + 6;
        const int  my = yStart + (hz - yStart) / 3;
        const bool moonOn = (mr >= 6 && my - mr - 2 >= yStart);
        const uint16_t disc   = blend(VAPOR_YELLOW, WHITE, 130);
        const uint16_t crater = blend(disc, BG, 60);
        const uint16_t halo   = blend(BG, disc, 60);
        if (moonOn) {
            t.fillCircle(mx, my, mr + 2, halo);
            t.fillCircle(mx, my, mr, disc);
            t.fillCircle(mx + mr / 3, my - mr / 3, mr / 4, crater);
            t.fillCircle(mx - mr / 3, my + mr / 5, mr / 3, crater);
            t.fillCircle(mx + mr / 5, my + mr / 2, mr / 5, crater);
        }

        // Two searchlights sweeping the sky. Drawn BEFORE the skyline on
        // purpose: with no alpha to spend, a beam painted over the buildings
        // would simply erase them, so instead the buildings cut off its base and
        // the beam reads as coming up off the rooftops. Three nested triangles
        // give it a bright core without any per-pixel blending.
        //
        // The length is clamped rather than fixed, because the band we are drawn
        // into does not start at the top of the panel: an unclamped beam paints
        // straight through the title bar.
        //
        // Over the moon, though, they are see-through. A solid beam used to
        // blot out whatever part of the moon it swept across. There is still no
        // alpha to spend on the whole sky -- reading pixels back is off limits
        // for a background -- but the moon does not need it: every pixel of it
        // is known from its own geometry. So each triangle is remembered as it
        // is drawn, and afterwards the moon's pixels that fall inside one are
        // repainted as the moon tinted by that beam, at the same strength the
        // beam has against the sky. Under a thousand pixels, before the skyline,
        // so the buildings still eclipse it as before.
        GS_MARK(0);
        int  tri[2][3][6];                       // [beam][level][x0,y0,x1,y1,x2,y2]
        bool triOn[2] = { false, false };
        {
            const uint16_t beam[3] = { blend(BG, CYAN, 96),
                                       blend(BG, CYAN, 66),
                                       blend(BG, CYAN, 44) };
            const float spMax = 0.055f * 3.0f;
            for (uint8_t L = 0; L < 2; L++) {
                const int   bx = L ? (w * 3 / 4) : (w / 5);
                const int   by = hz - (hz - yStart) * 3 / 10;
                const float a  = (L ? 2.20f : 0.95f)
                               + sinf((float)now / 1900.0f + (float)L * 2.1f) * 0.55f;
                float sm = sinf(a);
                const float s1 = sinf(a - spMax), s2 = sinf(a + spMax);
                if (s1 > sm) sm = s1;
                if (s2 > sm) sm = s2;
                if (sm < 0.15f) sm = 0.15f;
                float len = (float)(hz - yStart) * 1.6f;
                const float cap = ((float)by - (float)(yStart + 1)) / sm;
                if (len > cap) len = cap;
                if (len < 8.0f) continue;
                for (int q = 2; q >= 0; q--) {
                    const float sp = 0.055f * (float)(q + 1);
                    int* v = tri[L][q];
                    v[0] = bx;                                   v[1] = by;
                    v[2] = bx + (int)(cosf(a - sp) * len);       v[3] = by - (int)(sinf(a - sp) * len);
                    v[4] = bx + (int)(cosf(a + sp) * len);       v[5] = by - (int)(sinf(a + sp) * len);
                    t.fillTriangle(v[0], v[1], v[2], v[3], v[4], v[5], beam[q]);
                }
                triOn[L] = true;
                t.fillRect(bx - 1, by - 1, 3, 3, blend(CYAN, WHITE, 120));
            }
        }

        // The moon, seen through the beams -- see the note above the beams.
        // Every pixel of the halo disc is tested against the triangles exactly
        // as fillTriangle() was handed them, so the tint stops precisely where
        // the beam does, and the moon's own colour at each pixel is worked out
        // from the same three craters it was drawn with.
        GS_MARK(1);
        if (moonOn && (triOn[0] || triOn[1])) {
            static const uint8_t TINT[3] = { 96, 66, 44 };   // core, middle, edge
            auto inside = [](const int* v, int px, int py) {
                const long e0 = (long)(v[2] - v[0]) * (py - v[1]) - (long)(v[3] - v[1]) * (px - v[0]);
                const long e1 = (long)(v[4] - v[2]) * (py - v[3]) - (long)(v[5] - v[3]) * (px - v[2]);
                const long e2 = (long)(v[0] - v[4]) * (py - v[5]) - (long)(v[1] - v[5]) * (px - v[4]);
                return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
            };
            auto inCircle = [](int dx, int dy, int r) { return dx * dx + dy * dy <= r * r; };
            const int R = mr + 2;
            // Each beam triangle's bounding box, so a pixel nowhere near a
            // beam skips the three edge tests -- for every pixel of the moon,
            // every frame, those were 3.9 ms of the Gibson on the ESP32-C5
            // (2026-10-12). The same pixels come out either way.
            int  box[2][3][4];   // [beam][level][x0, y0, x1, y1]
            bool nearMoon = false;
            auto lo3 = [](int a, int b, int c) { return a < b ? (a < c ? a : c) : (b < c ? b : c); };
            auto hi3 = [](int a, int b, int c) { return a > b ? (a > c ? a : c) : (b > c ? b : c); };
            for (uint8_t L = 0; L < 2; L++) {
                if (!triOn[L]) continue;
                for (int q = 0; q < 3; q++) {
                    const int* v = tri[L][q];
                    int* b = box[L][q];
                    b[0] = lo3(v[0], v[2], v[4]); b[2] = hi3(v[0], v[2], v[4]);
                    b[1] = lo3(v[1], v[3], v[5]); b[3] = hi3(v[1], v[3], v[5]);
                    if (b[2] >= mx - R && b[0] <= mx + R && b[3] >= my - R && b[1] <= my + R) nearMoon = true;
                }
            }
            for (int py = my - R; nearMoon && py <= my + R; py++) {
                if (py < yStart) continue;
                for (int px = mx - R; px <= mx + R; px++) {
                    const int dx = px - mx, dy = py - my;
                    if (!inCircle(dx, dy, R)) continue;
                    // The innermost level of either beam over this pixel.
                    int lvl = 3;
                    for (uint8_t L = 0; L < 2; L++) {
                        if (!triOn[L]) continue;
                        for (int q = 0; q < 3 && q < lvl; q++) {
                            const int* b = box[L][q];
                            if (px < b[0] || px > b[2] || py < b[1] || py > b[3]) continue;
                            if (inside(tri[L][q], px, py)) { lvl = q; break; }
                        }
                    }
                    if (lvl > 2) continue;
                    uint16_t base = halo;
                    if (inCircle(dx, dy, mr)) {
                        base = disc;
                        if (inCircle(px - (mx + mr / 3), py - (my - mr / 3), mr / 4) ||
                            inCircle(px - (mx - mr / 3), py - (my + mr / 5), mr / 3) ||
                            inCircle(px - (mx + mr / 5), py - (my + mr / 2), mr / 5)) base = crater;
                    }
                    t.drawPixel(px, py, blend(base, CYAN, TINT[lvl]));
                }
            }
        }

        // The rear skyline: thin towers with real gaps between them, standing
        // still far behind the corridor. It does not scroll -- at that distance
        // parallax would be indistinguishable from a rendering fault, and
        // holding it still is most of what makes the moving towers read as
        // close. It sits LIGHTER than the sky band rather than darker, because a
        // distant city at night reads as lit rather than as a silhouette, and a
        // silhouette would disappear entirely above the band where the sky is
        // plain black.
        //
        // Laid out once, into per-mille fractions rather than pixels: the three
        // screens that draw this background each hand it a different band
        // height, so anything baked in pixels is right on one of them and wrong
        // on the other two.
        GS_MARK(2);
        auto& city    = bgS.city;            // bgst_gib::CityB
        auto& cityN   = bgS.cityN;
        auto& cityGen = bgS.cityGen;
        if (!cityGen) {
            cityGen = true;
            uint16_t cx = 6;
            for (uint8_t b = 0; b < GIB_CITY; b++) {
                // A bare multiplicative hash leaves neighbouring inputs
                // correlated inside any one bit field -- taking the widths from
                // it produced a near-monotonic ramp, a staircase rather than a
                // skyline. Two xorshift rounds decorrelate the fields.
                uint32_t r = (uint32_t)(b + 11) * 2654435761u;
                r ^= r >> 15; r *= 2246822519u; r ^= r >> 13;
                const uint16_t wf = (uint16_t)(34u + ((r >> 7) % 39u));
                if (cx + wf > 994u) break;
                city[cityN].xf   = cx;
                city[cityN].wf   = wf;
                city[cityN].hf   = (uint16_t)(150u + ((r >> 19) % 851u));
                city[cityN].tone = (uint8_t)((r >> 3) & 1u);
                cx = (uint16_t)(cx + wf + 12u + ((r >> 15) % 19u));
                cityN++;
            }
            // Rolling a hue per building leaves the colours badly skewed by
            // chance. Measured, this layout gave five teal, five green, two rose
            // and a SINGLE purple across thirteen buildings -- which is most of
            // why the purple did not read as a colour in the skyline at all.
            // Deal a balanced set and shuffle it instead, so each hue gets its
            // fair share of the row.
            for (uint8_t b = 0; b < cityN; b++) city[b].hue = (uint8_t)(b & 3u);
            for (uint8_t b = cityN; b > 1; b--) {
                uint32_t r = (uint32_t)(b + 41) * 2654435761u;
                r ^= r >> 15; r *= 2246822519u; r ^= r >> 13;
                const uint8_t j   = (uint8_t)(r % b);
                const uint8_t tmp = city[b - 1].hue;
                city[b - 1].hue = city[j].hue;
                city[j].hue     = tmp;
            }

            // No more than two of the same colour side by side, for the same
            // reason as the corridor: a uniform hash throws runs, and three
            // identical blocks in a row read as a mistake rather than as a city.
            // One forward pass is enough here -- unlike the corridor this row
            // does not wrap, and each fix is read back by the next check.
            for (uint8_t b = 2; b < cityN; b++) {
                if (city[b].hue != city[b - 1].hue ||
                    city[b - 1].hue != city[b - 2].hue) continue;
                uint32_t r = (uint32_t)(b + 29) * 2654435761u;
                r ^= r >> 15; r *= 2246822519u; r ^= r >> 13;
                city[b].hue = (uint8_t)((city[b].hue + 1u + (r % 3u)) % 4u);
            }

            // Neighbours have to differ in height by a wide margin, or the row
            // reads as a hedge. Generated freely, then any pair that landed too
            // close is pushed apart -- toward whichever side still has room.
            for (uint8_t pass = 0; pass < 4; pass++) {
                bool clean = true;
                for (uint8_t b = 1; b < cityN; b++) {
                    const int prev = (int)city[b - 1].hf;
                    int       cur  = (int)city[b].hf;
                    const int d    = (cur > prev) ? (cur - prev) : (prev - cur);
                    if (d >= 260) continue;
                    clean = false;
                    uint32_t r = (uint32_t)(b + 11) * 2654435761u;
                    r ^= r >> 15; r *= 2246822519u; r ^= r >> 13;
                    const int off = 260 + (int)((r >> 21) % 140u);
                    const int up  = prev + off, dn = prev - off;
                    cur = (cur >= prev) ? ((up <= 1000) ? up : dn)
                                        : ((dn >=  150) ? dn : up);
                    if (cur > 1000) cur = 1000;
                    if (cur <  150) cur =  150;
                    city[b].hf = (uint16_t)cur;
                }
                if (clean) break;
            }
            // Scale so the tallest reaches the very top of the sky band, just
            // under the readout. Scaling up can only widen the neighbour gaps,
            // so the contrast rule survives it.
            uint16_t top = 0;
            for (uint8_t b = 0; b < cityN; b++) if (city[b].hf > top) top = city[b].hf;
            if (top)
                for (uint8_t b = 0; b < cityN; b++)
                    city[b].hf = (uint16_t)((uint32_t)city[b].hf * 1000u / top);
        }

        // Each rear building takes its own hue. One shared teal across the
        // whole skyline made the corridor's three colours look like the only
        // palette in the scene, and a distant city is not monochrome.
        //
        // Purple is handled differently from the other three on purpose. It is
        // the darkest hue in the palette to begin with, so blending it toward
        // the background as far as the rest left a near-black smudge that read
        // as a gap in the skyline rather than as a building -- it gets the
        // shallowest blend of the four. And its windows are gold rather than a
        // tint of its own body: warm light against a cool wall is what makes a
        // block read as lit from inside, which is the whole trick a night
        // skyline runs on, and it is the one hue here cool enough to sell it.
        const uint16_t cityBase[4]   = { CYAN, VAPOR_PURPLE, GREEN, VAPOR_PINK };
        static const uint8_t CITY_DIM[4][2] = { {135,178}, {100,142}, {150,190}, {140,182} };
        const uint16_t cityWinC[4]   = { blend(CYAN,         BG, 40),
                                         blend(VAPOR_YELLOW, BG, 28),
                                         blend(GREEN,        BG, 45),
                                         blend(VAPOR_PINK,   BG, 40) };
        const int      skyTop   = yStart + 10;               // clear of the readout
        const int      maxH     = hz - skyTop;
        uint8_t        cityBudget = 140;
        if (maxH > 14) {
            for (uint8_t b = 0; b < cityN; b++) {
                const int bx   = (int)((uint32_t)city[b].xf * (uint32_t)w / 1000u);
                const int bwid = (int)((uint32_t)city[b].wf * (uint32_t)w / 1000u);
                const int bh   = (int)((uint32_t)city[b].hf * (uint32_t)maxH / 1000u);
                const int by   = hz - bh;
                if (bwid < 5 || bh < 7 || by < yStart) continue;
                const uint8_t  ch   = city[b].hue;
                const uint16_t base = cityBase[ch];
                t.fillRect(bx, by, bwid, bh, blend(base, BG, CITY_DIM[ch][city[b].tone]));
                t.drawFastHLine(bx, by, bwid, blend(base, BG, 70));
                const uint16_t wOn  = cityWinC[ch];
                const uint16_t wHot = blend(wOn, WHITE, 130);

                // At this size a building only reads as a building if its
                // windows sit on a grid and some of them are out; light them
                // evenly and it goes back to reading as a bar chart.
                // Aircraft warning lights, on the tall ones only. Each runs on
                // its own offset: real ones are not synchronised, and a row of
                // them blinking in step reads as a rendering artefact rather
                // than as a skyline.
                if (city[b].hf > 620) {
                    const int byy = by - 3;
                    if (byy >= yStart) {
                        const bool on = ((now + (uint32_t)b * 130u) % 1500u) < 480u;
                        t.fillRect(bx + bwid / 2 - 1, byy, 3, 3,
                                   on ? RED : blend(RED, BG, 190));
                    }
                }

                const int cols = (bwid - 3) / 5;
                const int rows = (bh   - 4) / 7;
                for (int c = 0; c < cols && cityBudget; c++) {
                    for (int rr = 0; rr < rows && cityBudget; rr++) {
                        const uint32_t q = ((uint32_t)(b  + 1) * 2654435761u)
                                         ^ ((uint32_t)(c  + 1) *      40503u)
                                         ^ ((uint32_t)(rr + 1) * 2246822519u);
                        const uint8_t k = (uint8_t)(q & 7u);
                        bool lit;
                        if      (k < 3u) lit = false;     // out, and staying out
                        else if (k < 6u) lit = true;      // on, and staying on
                        else {
                            // The quarter that changes. Each gets its OWN period
                            // and phase: run them off one shared clock and the
                            // whole skyline blinks at once, which reads as a
                            // display fault rather than as somebody turning a
                            // light off.
                            const uint32_t per = 2400u + ((q >> 5) % 6000u);
                            const uint32_t e   = (now + ((q >> 12) % per)) / per;
                            lit = ((q ^ (e * 2654435761u)) & 3u) != 0u;
                        }
                        if (!lit) continue;
                        t.fillRect(bx + 2 + c * 5, by + 4 + rr * 7, 2, 3,
                                   (k == 5u) ? wHot : wOn);
                        cityBudget--;
                    }
                }
            }
        }
    }

    GS_MARK(3);
    GP_MARK(1);
    // ---- floor -------------------------------------------------------
    {
        const float spacing = (float)GIB_SPAN / 17.0f;
        int last = 30000;
        for (int k = 1; k <= 24; k++) {
            const float z = (float)k * spacing - fmodf(flyZ, spacing);
            if (z < 30.0f) continue;
            const int gy = (int)(groundY(z) + 0.5f);
            // To the bottom of the band, not the text line: the counters sit
            // on plates of their own now, so the floor carries on under them.
            if (gy > yEnd - 1) continue;
            // Past a certain depth every row lands on the same screen line.
            // Drawing the rest does not add detail, it builds a solid slab
            // along the horizon.
            if (gy < hz + 3 || gy >= last - 1) break;
            last = gy;
            t.drawFastHLine(0, gy, w, (z > GIB_NEAR * 4.0f) ? gridFar : gridNear);
        }
        // Lanes to the vanishing point. A ground-plane lane projects to a
        // straight line out of the vanishing point, so these need no depth
        // maths of their own -- only the width they fan to at the bottom edge.
        const int fan = (int)((float)w * 0.124f);
        // Still aimed through the same point at yBot, just drawn on to yEnd.
        const float laneK = (float)(yEnd - 1 - hz) / floorH;
        for (int g = -5; g <= 5; g++)
            t.drawLine(w / 2, hz, w / 2 + (int)((float)(g * fan) * laneK), yEnd - 1, gridFar);

        // Packets running down the lanes toward you, one lane per WiFi channel,
        // and ONLY where that channel is actually carrying something. This is
        // the one part of the scene that goes quiet when the air does, which is
        // deliberate: the trace already keeps the screen alive with nothing on,
        // so the floor can afford to mean something instead.
        //
        // They travel in DEPTH rather than in screen space. A packet moving a
        // constant number of pixels per frame reads as sliding across a flat
        // picture; moving it through z and projecting makes it accelerate into
        // the foreground the way everything else here does.
        const uint16_t pktA = blend(CYAN,      WHITE, 100);
        const uint16_t pktB = blend(VAPOR_PINK, WHITE, 80);
        for (int g = -5; g <= 5; g++) {
            const uint8_t chn = (uint8_t)(1 + ((g + 5) * 12) / 10);
            const uint8_t act = eng.channelActivity(chn);
            if (act < 12) continue;
            const uint8_t  n   = (uint8_t)(1 + act / 40);
            const uint16_t per = (uint16_t)(2300u - (uint16_t)act * 14u);
            for (uint8_t k = 0; k < n; k++) {
                const float ph = fmodf((float)now / (float)per + (float)k / (float)n, 1.0f);
                const float z  = (float)GIB_SPAN * 0.8f * (1.0f - ph) + 60.0f;
                const int   gy = (int)groundY(z);
                if (gy > yEnd - 3 || gy < hz + 2) continue;
                const float lane = (float)(gy - hz) / floorH;
                const int   px   = w / 2 + (int)((float)(g * fan) * lane);
                const int   sz   = (lane > 0.55f) ? 4 : ((lane > 0.25f) ? 3 : 2);
                if (px - sz / 2 < 0 || px + sz > w) continue;
                t.fillRect(px - sz / 2, gy - sz / 2, sz, sz, (k & 1u) ? pktA : pktB);
            }
        }
    }

    GP_MARK(2);
    // ---- channel meter bridge ----------------------------------------
    // Thirteen live channel levels down the right edge, drawn BEFORE the
    // corridor so the towers pass in front of it.
    //
    // That ordering is the whole point. Painted on top it would win every
    // argument with the scene and take the right-hand quarter permanently,
    // which is exactly where the corridor is most worth looking at. Behind the
    // towers it reads as something standing in the city rather than a panel
    // stuck over the glass, and a near tower sweeping past simply eclipses a
    // few rows of it for a second.
    {
        const int rowH = (bandH - 6) / 13;
        if (rowH >= 5) {
            const int barW = (w >= 240) ? 11 : 8;
            const int barX = w - barW - 2;
            const int labX = barX - 14;

            // Peak hold on its own clock. channelActivity already holds a peak
            // and decays it 4 every 200 ms, which is fast enough that the bars
            // twitch; without a slower mark on top there is nothing steady
            // enough to actually read a level off.
            auto& peak   = bgS.peak;
            auto& peakAt = bgS.peakAt;
            if (now - peakAt > 90u) {
                peakAt = now;
                for (uint8_t c = 1; c <= 13; c++) if (peak[c]) peak[c]--;
            }

            // 215 landed on (0,36,0) -- dark green, blue quantised away, the
            // same trap as the sky band. 180 keeps a blue component and reads
            // as an unlit track rather than as more scenery.
            const uint16_t track = blend(CYAN, BG, 180);
            const uint16_t mark  = blend(CYAN, WHITE, 140);
            t.setTextSize(1);
            for (uint8_t c = 1; c <= 13; c++) {
                const uint8_t a = eng.channelActivity(c);
                if (a > peak[c]) peak[c] = a;

                const int ry = yStart + 3 + (int)(c - 1) * rowH;
                const int rh = rowH - 2;
                if (ry + rh > yBot) break;

                t.fillRect(barX, ry, barW, rh, track);
                const int fw = (int)a * barW / 100;
                if (fw > 0)
                    t.fillRect(barX, ry, fw, rh,
                               (a > 72) ? RED : ((a > 42) ? AMBER : GREEN));
                const int pw = (int)peak[c] * barW / 100;
                if (pw > 1) t.drawFastVLine(barX + pw - 1, ry, rh, mark);

                // Single digits shift right so the column right-aligns.
                t.setTextColor(a > 42 ? blend(CYAN, WHITE, 160) : blend(CYAN, BG, 130));
                t.setCursor(labX + (c < 10 ? 6 : 0), ry + (rh - 8) / 2 + 1);
                char cb[3];
                snprintf(cb, sizeof(cb), "%u", (unsigned)c);
                t.print(cb);
            }
        }
    }

    GP_MARK(3);
    // ---- towers, far to near -----------------------------------------
    uint8_t order[GIB_N];
    float   zs[GIB_N];
    for (uint8_t i = 0; i < GIB_N; i++) { order[i] = i; zs[i] = depthOf(i); }
    // Painter's order. At 22 items an insertion sort is both the clearest thing
    // to read and faster than anything cleverer.
    for (uint8_t i = 1; i < GIB_N; i++) {
        const uint8_t key = order[i];
        const float   kz  = zs[key];
        int j = (int)i - 1;
        while (j >= 0 && zs[order[j]] < kz) { order[j + 1] = order[j]; j--; }
        order[j + 1] = key;
    }

    // Distance is carried by haze as well as hue now. Fading a far tower toward
    // black is the obvious move and the wrong one -- black is exactly where dim
    // colours already land on this panel, so it reads as the tower switching off
    // rather than as it being far away. Tinting toward the sky's own colour
    // instead makes it recede into the sky. Same number of fills; one blend.
    const uint16_t haze = blend(BG, VAPOR_PURPLE, 110);

    int     ringX     = w / 2;
    uint8_t winBudget = 200;      // one very near tower can ask for more than this

    for (uint8_t n = 0; n < GIB_N; n++) {
        const uint8_t i = order[n];
        const float   z = zs[i];
        const float   s = f / z;
        const float  sw = (float)tw[i].wf * 0.001f * xUnit * s;
        const float  sh = (float)tw[i].hf * 0.001f * hUnit * s;
        const float sxc = (float)(w / 2) + (float)tw[i].xf * 0.001f * xUnit * s;

        int iw = (int)(sw + 0.5f); if (iw < 1) iw = 1;
        int ih = (int)(sh + 0.5f); if (ih < 1) ih = 1;
        const int x0 = (int)(sxc - sw * 0.5f + 0.5f);
        const int y0 = (int)(groundY(z) - sh  + 0.5f);
        if (x0 >= w || x0 + iw <= 0) continue;

        // Clip to the band by hand. fillRect clips to the panel, not to the
        // strip we were given, and a near tower is several times taller than
        // that strip -- unclipped it paints over the title bar.
        int clipX = x0, clipW = iw;
        if (clipX < 0)          { clipW += clipX; clipX = 0; }
        if (clipX + clipW > w)    clipW = w - clipX;
        int clipY = y0, clipH = ih;
        if (clipY < yStart)     { clipH -= (yStart - clipY); clipY = yStart; }
        if (clipY + clipH > yBot) clipH = yBot - clipY;
        if (clipW <= 0 || clipH <= 0) continue;

        if (locked && lockIdx >= 0 && (uint8_t)lockIdx == i) {
            ringX = (int)sxc;
            t.fillRect(clipX, clipY, clipW, clipH,
                       blend(BG, blend(lockCol, WHITE, 40), (uint16_t)(150.0f + 105.0f * lockA)));
            // The fill already carries the detection's own colour, and that
            // colour is frequently the same hue as the towers either side of it.
            // The outline and reticle go white, which appears nowhere else on
            // screen except the trace.
            if (x0 >= 0 && x0 < w)                   t.drawFastVLine(x0, clipY, clipH, traceLit);
            if (x0 + iw - 1 >= 0 && x0 + iw - 1 < w) t.drawFastVLine(x0 + iw - 1, clipY, clipH, traceLit);
            if (y0 >= yStart && y0 < yBot)           t.drawFastHLine(clipX, y0, clipW, traceLit);

            // Reticle. Each bracket is bounds-checked on its own: a near tower
            // is clipped at both the top and the bottom of the band, so gating
            // the whole reticle on both corners being inside meant the biggest
            // and most worth marking locks drew no reticle whatsoever.
            const int L   = (clipW < 26) ? (clipW / 2 + 1) : 12;
            const int rx0 = clipX - 3, rx1 = clipX + clipW + 2;
            const int ry0 = clipY - 3, ry1 = clipY + clipH + 2;
            if (L > 1) {
                if (ry0 >= yStart) {
                    t.drawFastHLine(rx0, ry0, L, traceLit); t.drawFastHLine(rx1 - L, ry0, L, traceLit);
                    t.drawFastVLine(rx0, ry0, L, traceLit); t.drawFastVLine(rx1, ry0, L, traceLit);
                }
                if (ry1 < yBot) {
                    t.drawFastHLine(rx0, ry1, L, traceLit);     t.drawFastHLine(rx1 - L, ry1, L, traceLit);
                    t.drawFastVLine(rx0, ry1 - L, L, traceLit); t.drawFastVLine(rx1, ry1 - L, L, traceLit);
                }
                if (ry0 < yStart && ry1 >= yBot) {
                    // Both ends off the band: mark the middle instead, so a
                    // full-height lock is still visibly bracketed.
                    const int my = clipY + clipH / 2;
                    t.drawFastHLine(rx0, my, L, traceLit); t.drawFastHLine(rx1 - L, my, L, traceLit);
                }
            }
            continue;
        }

        const uint8_t h = tw[i].hue;
        if (z > GIB_NEAR * 5.2f) {
            // Far tier: one flat block with a lit roof line, well into the haze.
            // Windows are sub-pixel out here and would buy nothing but calls.
            t.fillRect(clipX, clipY, clipW, clipH, blend(shade[h], haze, 150));
            if (y0 >= yStart && y0 < yBot)
                t.drawFastHLine(clipX, y0, clipW, blend(face[h], haze, 120));
            continue;
        }

        // Mid tier fades into the same haze on a ramp, so there is no step
        // between the two tiers.
        uint16_t hzT = 0;
        if (z > GIB_NEAR * 1.4f) {
            const float f2 = (z - GIB_NEAR * 1.4f) / (GIB_NEAR * 4.0f) * 140.0f;
            hzT = (f2 > 140.0f) ? 140u : (uint16_t)f2;
        }
        const uint16_t faceC  = hzT ? blend(face[h],  haze, hzT) : face[h];
        const uint16_t shadeC = hzT ? blend(shade[h], haze, hzT) : shade[h];
        const uint16_t edgeC  = hzT ? blend(edge[h],  haze, hzT) : edge[h];

        // The site paints each face with a horizontal gradient. RGB332 has no
        // smooth ramp to give, so it becomes two flat bands -- a lit side and a
        // shaded one -- which is also two fillRects instead of a per-column loop.
        int litW = (int)(sw * 0.58f + 0.5f); if (litW < 1) litW = 1;
        {
            int lx = x0, lw = litW;
            if (lx < 0)      { lw += lx; lx = 0; }
            if (lx + lw > w)   lw = w - lx;
            if (lw > 0) t.fillRect(lx, clipY, lw, clipH, faceC);
            int dx = x0 + litW, dw = iw - litW;
            if (dx < 0)      { dw += dx; dx = 0; }
            if (dx + dw > w)   dw = w - dx;
            if (dw > 0) t.fillRect(dx, clipY, dw, clipH, shadeC);
        }
        if (x0 >= 0 && x0 < w)                   t.drawFastVLine(x0, clipY, clipH, edgeC);
        if (x0 + iw - 1 >= 0 && x0 + iw - 1 < w) t.drawFastVLine(x0 + iw - 1, clipY, clipH, edgeC);
        if (y0 >= yStart && y0 < yBot)           t.drawFastHLine(clipX, y0, clipW, edgeC);

        // Rim glow: one dim pixel of spill just OUTSIDE the silhouette. Not a
        // real bloom -- that needs to read back the framebuffer, which this
        // panel will not do at any sane speed -- but against a black sky a dim
        // outline is what light spilling off an edge actually looks like, and
        // it costs three fast lines.
        if (z < GIB_NEAR * 4.0f) {
            const uint16_t halo = blend(edgeC, BG, 150);
            if (x0 - 1 >= 0)                     t.drawFastVLine(x0 - 1, clipY, clipH, halo);
            if (x0 + iw < w)                     t.drawFastVLine(x0 + iw, clipY, clipH, halo);
            if (y0 - 1 >= yStart && y0 - 1 < yBot) t.drawFastHLine(clipX, y0 - 1, clipW, halo);
        }

        // Mainframe lights. The site re-rolls Math.random() for every window on
        // every frame; at two pixels that reads as static rather than as
        // blinkenlights, so each cell gets a fixed role from a hash instead --
        // dark, steady, or a blinker with its own period. A lock divides every
        // blinker's period by three, so the racks visibly quicken on a catch.
        if (z < GIB_NEAR * 3.4f && iw >= 9 && ih >= 16 && winBudget) {
            int cols = (iw - 3) / 4; if (cols > 5) cols = 5;
            const uint16_t wcol = win[h];
            const uint16_t wlit = blend(win[h], WHITE, 165);   // the glitter
            // Start at the first row that is actually inside the band. Walking
            // down from the roof wasted the budget on rows far above the strip
            // and then ran out -- so the nearest and biggest towers, the ones
            // whose lights you can actually see, came out completely dark.
            int wr = (yStart - (y0 + 4)) / 5;
            if (wr < 0) wr = 0;
            for (int guard = 0; guard < 44 && winBudget; guard++, wr++) {
                const int wy = y0 + 4 + wr * 5;
                if (wy + 2 > yBot || wy > y0 + ih - 4) break;
                if (wy < yStart) continue;
                for (int c = 0; c < cols && winBudget; c++) {
                    const uint32_t hsh = ((uint32_t)(i  + 1) * 2654435761u)
                                       ^ ((uint32_t)(c  + 1) *      40503u)
                                       ^ ((uint32_t)(wr + 1) * 2246822519u);
                    const uint8_t kind = (uint8_t)(hsh & 7u);
                    if (kind < 1u) continue;                       // permanently dark
                    if (kind >= 3u) {                              // a blinker
                        uint16_t per = (uint16_t)(180u + ((hsh >> 3) % 820u));
                        if (locked) per = (uint16_t)(per / 3u + 45u);
                        if (((now / per) & 1u) == 0u) continue;
                    }
                    const int wx = x0 + 2 + c * 4;
                    if (wx < 0 || wx + 2 > w) continue;
                    t.fillRect(wx, wy, 2, 2, ((hsh >> 20) & 7u) ? wcol : wlit);
                    winBudget--;
                }
            }
        }
    }

    GP_MARK(4);
    // ---- the instrument ----------------------------------------------
    // In whole numbers, x 256 throughout (isin256, turnOf): two or three
    // sines for every other column, and on the ESP32-C5 -- no floating-point
    // unit -- that was most of a 60 ms background on the Marauder V8
    // (2026-10-12). The shape is the same; only the arithmetic moved.
    const int      mid = yStart + bandH * 56 / 100;
    const int32_t  lim = bandH * 6144 / 100;            // x 256: bandH x 0.24
    const uint16_t traceCol = locked ? blend(traceLit, lockCol, (uint16_t)(90.0f * lockA))
                                     : traceLit;
    const uint16_t t300 = turnOf(now, 300.0f), t190 = turnOf(now, 190.0f), t38 = turnOf(now, 38.0f);
    const int32_t  lockLeft = locked ? (int32_t)((1.0f - lockK) * 256.0f) : 0;   // x 256
    int prevY = mid;
    for (int x = 0; x < w; x += 2) {
        const int chf = 256 + (x * 12 * 256) / (w - 1);   // x 256: channel 1..13 across the width
        int c0 = chf >> 8; if (c0 < 1) c0 = 1; if (c0 > 13) c0 = 13;
        const int c1 = (c0 < 13) ? c0 + 1 : 13;
        const int fr = chf - c0 * 256;
        int act = ((int)eng.channelActivity((uint8_t)c0) * (256 - fr)
                 + (int)eng.channelActivity((uint8_t)c1) * fr) / 100;   // x 256, 0..1
        if (act > 256) act = 256;

        int32_t v = isin256((uint16_t)(x * 647  + t300)) * lim * 15 / 25600     // x 0.062 rad, x 0.15
                  + isin256((uint16_t)(x * 1784 - t190)) * lim * 10 / 25600;    // x 0.171 rad, x 0.10
        v -= act * lim * 85 / 25600;                // real traffic pushes the trace up
        if (locked) {
            const int d = x - ringX;
            int32_t bell = 65536 / (256 + d * d * 282 / 1000);   // x 256: 1 / (1 + d^2 x 0.0011)
            bell = bell * bell / 256;                // tails tight enough to be local
            v += (int32_t)((int64_t)bell * isin256((uint16_t)(d * 4381 - t38)) * lim * 17 * lockLeft
                           / ((int64_t)10 * 256 * 256 * 256));   // d x 0.42 rad, x 1.7
        }
        if (v >  lim) v =  lim;
        if (v < -lim) v = -lim;

        const int y = mid + v / 256;
        int a = (y < prevY) ? y : prevY;
        int b = (y > prevY) ? y : prevY;
        if (a < yStart)   a = yStart;
        if (b + 2 > yBot) b = yBot - 2;
        if (b >= a) t.fillRect(x, a, 2, b - a + 2, traceCol);
        prevY = y;
    }

    GP_MARK(5);
    // ---- the feed ----------------------------------------------------
    t.setTextSize(1);
    const uint8_t step = (uint8_t)((now / 620u) % GIB_FEED_N);
    for (int i = 0; i < 3; i++) {
        const int fy = yBot - 9 - i * 9;
        if (fy < hz + 2) break;
        t.setCursor(3, fy);
        if (i == 0 && locked) {
            t.setTextColor(lockCol);
            t.print("> ");
            t.print(detectionTypeName(lockType));
            t.print(" :: LOCKED");
        } else {
            t.setTextColor(blend(BG, GREEN, (uint16_t)(256 - i * 60)));
            t.print("> ");
            t.print(GIB_FEED[(step + GIB_FEED_N - (uint8_t)i) % GIB_FEED_N]);
            t.print("_");
        }
    }
    // Clear of the settings icon, which owns this corner.
    //
    // drawSettingsIcon() blanks a SETTINGS_ICON_W x ICON_BOX_H box at the
    // top-left every frame, and it runs AFTER the background -- so this
    // label lost its first four characters and read "ON // 2.4GHz" on the
    // board. Those two corner icons are the last thing left of the old title
    // bar: the bar went, the controls stayed, and the row they sit in became
    // the background's, which is where this label had already put itself.
    //
    // It only dodges when it would actually collide. Drawn as a dimmed
    // backdrop on the sub-screens this band can start further down, and then
    // there is nothing up there to dodge.
    t.setTextColor(edge[0], BG);
    const int labelY = yStart + 1;
    t.setCursor(labelY < ICON_BOX_H ? SETTINGS_ICON_W + 3 : 3, labelY);
    t.print("GIBSON // 2.4GHz");
    GP_MARK(6);
#if SQW_GIB_PROFILE
    if (++s_gpN == 32) {
        Serial.printf("[gib] us/frame: setup %lu  sky %lu  floor %lu  meters %lu  towers %lu  trace %lu  feed %lu\n",
                      s_gp[0] / 32, s_gp[1] / 32, s_gp[2] / 32, s_gp[3] / 32, s_gp[4] / 32, s_gp[5] / 32, s_gp[6] / 32);
        Serial.printf("[gib] sky: fill+stars+moon %lu  beams %lu  moon-in-beams %lu  city %lu\n",
                      s_gs[0] / 32, s_gs[1] / 32, s_gs[2] / 32, s_gs[3] / 32);
        memset(s_gs, 0, sizeof s_gs);
        memset(s_gp, 0, sizeof s_gp); s_gpN = 0;
    }
#endif
}


// Sky gradient color at a given y, sampled by both drawSunsetSky (to
// paint the sky) and drawSunsetSun (to paint its horizon-cutout
// stripes with the matching sky color instead of a flat erase) so the
// sun reads as sinking INTO the sky rather than punching a hole in it.
//
// In 1/256ths rather than floats: it is asked once per sky row and once per
// water row, and on the ESP32-C5 (no floating-point unit) the float version
// was a measurable slice of SYNTHWAVE's frame.

// ---- scene slice: SYNTHWAVE -----------------------------------------
static uint16_t sunsetSkyColorAt(TFT_eSPI& t, int y, int yTop, int yHoriz) {
    const int span = yHoriz - yTop;
    int tt = span > 0 ? ((y - yTop) * 256) / span : 0;   // 0..256
    if (tt < 0)   tt = 0;
    if (tt > 256) tt = 256;
    uint8_t r, g, b;
    if (tt < 128) {
        const int bl = tt * 2;
        r = (uint8_t)((15 * 256 + bl * 150) / 256); g = 0; b = (uint8_t)((55 * 256 - bl * 20) / 256);
    } else {
        const int bl = (tt - 128) * 2;
        r = (uint8_t)((165 * 256 + bl * 90) / 256); g = (uint8_t)((bl * 75) / 256); b = (uint8_t)((35 * 256 - bl * 15) / 256);
    }
    return t.color565(r, g, b);
}

void drawSunsetSky(TFT_eSPI& t, uint32_t now, int yTop, int yHoriz) {
    int w = t.width();
    for (int y = DrawBand::top(yTop); y < DrawBand::bot(yHoriz); y++) {
        t.drawFastHLine(0, y, w, sunsetSkyColorAt(t, y, yTop, yHoriz));
    }

    // A handful of twinkling stars in the upper sky.
    static const uint8_t N = 10;
    static uint8_t sx[N], sy[N], sph[N];
    static bool inited = false;
    if (!inited) {
        for (int i = 0; i < N; i++) {
            sx[i]  = (uint8_t)random(4, 236);
            sy[i]  = (uint8_t)(yTop + 2 + random(0, (yHoriz - yTop) * 2 / 3));
            sph[i] = (uint8_t)random(0, 256);
        }
        inited = true;
    }
    for (int i = 0; i < N; i++) {
        uint32_t tw = (now / 10 + (uint32_t)sph[i] * 22) % 300;
        if (tw > 220) continue;
        uint8_t bri = (tw < 100) ? 255 : (uint8_t)(255 - (tw - 100) * 3);
        t.drawPixel(sx[i], sy[i], t.color565(bri, bri, (uint8_t)(bri * 0.88f)));
    }
}

void drawSunsetSun(TFT_eSPI& t, int cx, int cy, int r, int yTop, int yHoriz) {
    t.fillCircle(cx, cy, r,      (uint16_t)0xF98A);
    t.fillCircle(cx, cy, r -  6, (uint16_t)0xFB25);
    t.fillCircle(cx, cy, r - 13, (uint16_t)0xFD22);
    t.fillCircle(cx, cy, r - 20, (uint16_t)0xFEA8);
    t.fillCircle(cx, cy, r - 27 > 0 ? r - 27 : 1, (uint16_t)0xFF92);

    // Horizon cutout stripes, widening toward the bottom, each painted
    // with the sky color at that exact row so the sun blends into the
    // gradient behind it instead of showing a flat erased slit.
    for (int stripe = 1; stripe <= 9; stripe++) {
        int sy2 = cy + stripe * 4;
        if (sy2 >= cy + r) break;
        int delta = sy2 - cy;
        if (delta <= 0 || delta >= r) continue;
        int half = (int)sqrtf((float)(r * r - delta * delta));
        t.fillRect(cx - half, sy2, half * 2, 2, sunsetSkyColorAt(t, sy2, yTop, yHoriz));
    }
    t.drawCircle(cx, cy, r, (uint16_t)0xFF5D);
}

void drawSeagulls(TFT_eSPI& t, uint32_t now, int yTop, int yHoriz) {
    struct Bird { int16_t x, y; uint8_t speed; bool dir; };
    static const uint8_t N = 3;
    static Bird birds[N];
    static bool inited = false;
    static uint32_t lastStep = 0;
    int w = t.width();

    if (!inited) {
        for (int i = 0; i < N; i++) {
            birds[i].x     = (int16_t)random(0, w);
            birds[i].y     = (int16_t)(yTop + 4 + random(0, yHoriz - yTop - 12));
            birds[i].speed = (uint8_t)(1 + random(0, 3));
            birds[i].dir   = (random(0, 2) == 0);
        }
        inited = true;
        lastStep = now;
    }

    // Advance roughly every 40ms regardless of how often we're called,
    // so wing-flap speed doesn't depend on the caller's frame rate.
    if (now - lastStep >= 40) {
        lastStep = now;
        for (int i = 0; i < N; i++) {
            if (birds[i].dir) {
                birds[i].x += birds[i].speed;
                if (birds[i].x > w + 12) {
                    birds[i].x = -12;
                    birds[i].y = (int16_t)(yTop + 4 + random(0, yHoriz - yTop - 12));
                }
            } else {
                birds[i].x -= birds[i].speed;
                if (birds[i].x < -12) {
                    birds[i].x = (int16_t)(w + 12);
                    birds[i].y = (int16_t)(yTop + 4 + random(0, yHoriz - yTop - 12));
                }
            }
        }
    }

    uint16_t col = (uint16_t)0x1845;
    for (int i = 0; i < N; i++) {
        int bx = birds[i].x, by = birds[i].y;
        if (bx < -8 || bx > w + 8 || by < yTop || by >= yHoriz) continue;
        t.drawLine(bx - 5, by - 2, bx,     by,     col);
        t.drawLine(bx,     by,     bx + 5, by - 2, col);
    }
}

void drawRetroFloor(TFT_eSPI& t, uint32_t now, int yHoriz, int yBottom) {
    int w = t.width();
    for (int y = DrawBand::top(yHoriz); y < DrawBand::bot(yBottom); y++) {
        float tt = (float)(y - yHoriz) / (float)(yBottom - yHoriz);
        uint8_t b = (uint8_t)(15 + 30 * tt);
        t.drawFastHLine(0, y, w, t.color565(b, 0, (uint8_t)(b * 0.7f)));
    }
    t.drawFastHLine(0, yHoriz - 1, w, (uint16_t)0xFAD0);
    t.drawFastHLine(0, yHoriz,     w, (uint16_t)0x88C8);

    int vanishX = w / 2;
    uint16_t gridCol = blend(BG, CYAN, 55);
    for (int i = 0; i <= 8; i++) {
        int xBot = (int)(((float)i / 8.0f) * w);
        t.drawLine(xBot, yBottom, vanishX, yHoriz, gridCol);
    }

    // Horizontal rungs scroll outward from the horizon toward the
    // viewer on a loop — a static grid read as the animation being
    // absent entirely down here, next to the moving sky above it.
    const uint32_t period = 900;
    float basePhase = (float)(now % period) / (float)period;
    for (int i = 0; i < 5; i++) {
        float tt = fmodf(basePhase + (float)i / 5.0f, 1.0f);
        int y = yHoriz + (int)(tt * tt * (yBottom - yHoriz));
        uint8_t fade = (uint8_t)(255 - tt * 120);
        t.drawFastHLine(0, y, w, blend(BG, gridCol, fade));
    }
}

// Colour of the sun at a normalised radius (0 = core, 1 = rim),
// matching drawSunsetSun's five concentric bands. Split out so the
// water reflection below can shade itself the same way without
// re-drawing circles it would then have to distort.
// sunBandColor() with rr = ad / r taken as whole numbers: the water's
// reflection asks once a row, and the C5 has no floating point.
static uint16_t sunBandColorAt(int ad, int r) {
    if (ad * 100 > 88 * r) return (uint16_t)0xF98A;
    if (ad * 100 > 72 * r) return (uint16_t)0xFB25;
    if (ad * 100 > 54 * r) return (uint16_t)0xFD22;
    if (ad * 100 > 36 * r) return (uint16_t)0xFEA8;
    return                        (uint16_t)0xFF92;
}
// floor(sqrt(v)) for v >= 0, in whole numbers.
static int isqrtInt(int v) {
    if (v <= 0) return 0;
    uint32_t x = (uint32_t)v, r = 0, bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit) {
        if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return (int)r;
}
static uint16_t sunBandColor(TFT_eSPI& t, float rr) {
    if (rr > 1.0f) rr = 1.0f;
    if (rr > 0.88f) return (uint16_t)0xF98A;
    if (rr > 0.72f) return (uint16_t)0xFB25;
    if (rr > 0.54f) return (uint16_t)0xFD22;
    if (rr > 0.36f) return (uint16_t)0xFEA8;
    return                 (uint16_t)0xFF92;
}

// ---- SYNTHWAVE ------------------------------------------------------
// The boot splash already composed a sunset sky, a scanline-cut sun,
// gulls and a neon grid -- and then threw it away after three seconds.
// This is that scene promoted to a real background (and now used by the
// splash too), plus the parts that make it read as a *place* rather
// than a backdrop:
//
//   - a reflection in the floor, so the ground is a wet surface rather
//     than a flat plane.
//   - the sun's reflection shimmering with its own travelling gaps and
//     horizontal displacement, so the surface never slides as one
//     rigid sheet.
//   - a two-layer parallax ridgeline for depth at the horizon.
//   - a bloom band where the sun meets the waterline.
//
// Deliberately none of this reads pixels back. A true mirror would
// sample the framebuffer and warp it: ~32,000 readPixel/drawPixel pairs
// per frame, which on this hardware costs more than the entire rest of
// the frame does. Instead the reflection is recomputed from the same
// gradient function and circle equation the sky and sun were drawn
// from, one span per row -- a few hundred draw calls rather than tens
// of thousands, and it looks identical because it is the same maths.
// -DSQW_SYNTH_PROFILE=1 (bench): microseconds per part of the scene, every
// 32 frames on the console. How the water was found to be 70 ms on the C5.
#if SQW_SYNTH_PROFILE
static uint32_t s_sp[8], s_spN = 0, s_spAt = 0;
#define SP_MARK(i) do { const uint32_t _m = micros(); s_sp[i] += _m - s_spAt; s_spAt = _m; } while (0)
#else
#define SP_MARK(i) do {} while (0)
#endif
void drawSynthwave(TFT_eSPI& t, uint32_t now, int yTop, int yBottom,
                   float horizonFrac = 0.44f) {
#if SQW_SYNTH_PROFILE
    s_spAt = micros();
#endif
    const int w = t.width();
    const int band = yBottom - yTop;
    if (band < 48 || w < 32) return;

    if (horizonFrac < 0.15f) horizonFrac = 0.15f;
    if (horizonFrac > 0.85f) horizonFrac = 0.85f;
    const int yHoriz = yTop + (int)(band * horizonFrac);
    const int skyH   = yHoriz - yTop;
    const int seaH   = yBottom - yHoriz;
    if (skyH < 8 || seaH < 8) return;

    // ---- sky -------------------------------------------------------
    for (int y = DrawBand::top(yTop); y < DrawBand::bot(yHoriz); y++) {
        t.drawFastHLine(0, y, w, sunsetSkyColorAt(t, y, yTop, yHoriz));
    }

    // Stars spread across the real panel width rather than a fixed 240
    // -- the boot splash star field predates this scene being used on a
    // 320px-wide rotation, and bunches to the left there. Re-seeded if
    // the band changes shape, i.e. on rotate.
    static const uint8_t NSTAR = 18;
    static uint16_t stx[NSTAR];
    static uint8_t  sty[NSTAR], stph[NSTAR];
    static bool     starsInited = false;
    static int      starW = 0, starH = 0;
    if (!starsInited || starW != w || starH != skyH) {
        for (uint8_t i = 0; i < NSTAR; i++) {
            stx[i]  = (uint16_t)random(2, w - 2);
            sty[i]  = (uint8_t)random(0, skyH * 3 / 4);
            stph[i] = (uint8_t)random(0, 256);
        }
        starsInited = true; starW = w; starH = skyH;
    }
    for (uint8_t i = 0; i < NSTAR; i++) {
        uint32_t tw = (now / 10 + (uint32_t)stph[i] * 22) % 300;
        if (tw > 220) continue;
        uint8_t bri = (tw < 100) ? 255 : (uint8_t)(255 - (tw - 100) * 3);
        t.drawPixel(stx[i], yTop + sty[i], t.color565(bri, bri, (uint8_t)(bri * 0.88f)));
    }

    SP_MARK(0);
    // ---- sun -------------------------------------------------------
    const int sunR  = (skyH * 4) / 5;
    const int sunCx = w / 2;
    // Sunk further as it grew: at this radius a third of it above the
    // horizon put the top edge off the band entirely.
    const int sunCy = yHoriz - (sunR / 4);
    drawSunsetSun(t, sunCx, sunCy, sunR, yTop, yHoriz);
    SP_MARK(1);

    // ---- ridgeline -------------------------------------------------
    // Two layers, paler and taller behind, darker in front, so the
    // horizon has depth instead of being a bare line. Fixed profiles
    // generated once: a ridgeline that reshuffled every frame would
    // read as noise rather than landscape.
    static const uint8_t NPEAK = 9;
    static uint8_t farPk[NPEAK], nearPk[NPEAK];
    static bool ridgeInited = false;
    if (!ridgeInited) {
        for (uint8_t i = 0; i < NPEAK; i++) {
            farPk[i]  = (uint8_t)random(30, 100);
            nearPk[i] = (uint8_t)random(14,  58);
        }
        ridgeInited = true;
    }
    const int farMax  = skyH / 4;
    const int nearMax = skyH / 6;
    for (uint8_t layer = 0; layer < 2; layer++) {
        const uint8_t* pk = layer ? nearPk : farPk;
        int      maxH = layer ? nearMax : farMax;
        uint16_t c    = layer ? (uint16_t)0x1824 : (uint16_t)0x3868;
        int step = w / (NPEAK - 1);
        if (step < 1) step = 1;
        for (uint8_t i = 0; i + 1 < NPEAK; i++) {
            int x0 = i * step, x1 = (i + 1) * step;
            int h0 = (pk[i]     * maxH) / 100;
            int h1 = (pk[i + 1] * maxH) / 100;
            for (int x = x0; x <= x1 && x < w; x++) {
                // The straight line between the two peaks, in whole numbers.
                const int hh = h0 + (x1 > x0 ? ((h1 - h0) * (x - x0)) / (x1 - x0) : 0);
                if (hh > 0) t.drawFastVLine(x, yHoriz - hh, hh, c);
            }
        }
    }

    SP_MARK(2);
    // ---- birds -----------------------------------------------------
    // Drawn after the ridgeline so nothing occludes them: they are the
    // nearest thing in the scene. Position is derived straight from
    // `now` rather than integrated frame to frame -- no accumulated
    // state means no drift, and no dt to clamp when the frame rate
    // moves around.
    //
    // The silhouette colour is deliberately close to the darkest part of
    // the sky. Crossing the sun they read as hard cut-outs, which is the
    // shot; out over open sky they nearly vanish, which is both cheaper
    // to look at and roughly what a distant bird actually does.
    {
        static const uint8_t NBIRD = 5;
        static uint8_t birdY[NBIRD], birdSz[NBIRD];
        static bool birdsInited = false;
        static int  birdW = 0, birdH = 0;
        if (!birdsInited || birdW != w || birdH != skyH) {
            for (uint8_t i = 0; i < NBIRD; i++) {
                // Upper two thirds of the sky: low enough to cross the
                // sun, high enough to clear the ridgeline.
                birdY[i]  = (uint8_t)random(2, (skyH * 2) / 3);
                birdSz[i] = (uint8_t)random(3, 6);
            }
            birdsInited = true; birdW = w; birdH = skyH;
        }
        const uint16_t birdCol = (uint16_t)0x1824;
        const uint32_t span    = (uint32_t)(w + 28);
        for (uint8_t i = 0; i < NBIRD; i++) {
            // 0.009, 0.014 or 0.019 px per ms, in whole numbers: the C5 has
            // no floating-point unit, and a float `now` loses whole
            // milliseconds after four hours up.
            const uint32_t spd = 9 + (uint32_t)(i % 3) * 5;          // px per 1000 ms
            const int   x   = (int)(((uint64_t)now * spd / 1000 + (uint32_t)i * 63) % span) - 14;
            const int   y   = yTop + birdY[i];
            if (y < yTop + 1 || y >= yHoriz - 1) continue;
            const int   sz  = birdSz[i];
            // Wing beat. Each bird carries its own phase so the flock
            // does not pulse in unison, which reads as one object.
            const int   flap = isin256((uint16_t)(turnOf(now, 120.0f + i * 17.0f) + i * 17731));   // + i x 1.7 rad
            const int   dy   = (flap * sz * 179) / 65536;                                         // x 0.7
            if (x - sz < 0 || x + sz >= w) continue;
            // Two shallow strokes per wing give the gull kink; a single
            // straight V reads as a chevron, not a bird.
            t.drawLine(x - sz,     y - dy,     x - sz / 2, y,          birdCol);
            t.drawLine(x - sz / 2, y,          x,          y - dy / 2, birdCol);
            t.drawLine(x + sz,     y - dy,     x + sz / 2, y,          birdCol);
            t.drawLine(x + sz / 2, y,          x,          y - dy / 2, birdCol);
        }
    }

    SP_MARK(3);
    // ---- horizon bloom ---------------------------------------------
    for (int dy = -2; dy <= 1; dy++) {
        int y = yHoriz + dy;
        if (y < yTop || y >= yBottom) continue;
        uint8_t a = (dy == -1 || dy == 0) ? 235 : 120;
        t.drawFastHLine(0, y, w, blend((uint16_t)0x5847, (uint16_t)0xFCB7, a));
    }

    // ---- water -----------------------------------------------------
    // Sky and sun, mirrored and foreshortened, in a single pass per row:
    // the surface colour first, then the sun's reflection blended over
    // it where the mirrored row crosses the sun's circle.
    //
    // The sky reflection is not displaced horizontally, because it is a
    // flat horizontal gradient -- sliding it sideways would cost time
    // and show nothing. What reads as a moving surface is a travelling
    // *brightness* ripple, one sinf per row. The sun's reflection does
    // get displaced, because there the shape is visible.
    //
    // All in whole numbers (isin256, turnOf): up to six sines a row, a
    // hundred-odd rows, and on the ESP32-C5 -- no floating-point unit --
    // each sinf() was a hundred microseconds of software arithmetic. The
    // water alone took 70 ms of an 85 ms frame on the Marauder V8
    // (2026-10-12). d, the depth from horizon (0) to viewer (1), is kept as
    // the row offset dy over seaH; each "d x k radians" becomes
    // dy x (k x 65536 / 2 pi) / seaH of a sixteen-bit turn.
    const uint16_t waterBase = (uint16_t)0x0803;
    const uint16_t t210 = turnOf(now, 210.0f), t130 = turnOf(now, 130.0f);
    const uint16_t t190 = turnOf(now, 190.0f), t310 = turnOf(now, 310.0f);
    const uint16_t t260 = turnOf(now, 260.0f), t153 = turnOf(now, 260.0f / 1.7f);
    for (int y = DrawBand::top(yHoriz); y < DrawBand::bot(yBottom); y++) {
        const int dy = y - yHoriz;                            // d = dy / seaH
        const int srcY = yHoriz - (dy * skyH * 82) / (seaH * 100);

        // Two ripple rates so the surface never pulses uniformly.
        const int rip = isin256((uint16_t)((dy * 354633) / seaH - t210))            // d x 34
                      + isin256((uint16_t)((dy * 636253) / seaH + t130)) / 2;       // d x 61
        int dim = 196 - (dy * 118) / seaH + (rip * 17) / 256;
        if (dim < 24)  dim = 24;
        if (dim > 255) dim = 255;
        const uint16_t waterC =
            blend(waterBase, sunsetSkyColorAt(t, srcY, yTop, yHoriz), (uint8_t)dim);
        t.drawFastHLine(0, y, w, waterC);

        // Sun reflection: same circle equation as the real sun, taken on
        // the mirrored row.
        const int delta = srcY - sunCy;
        if (delta <= -sunR || delta >= sunR) continue;
        const int half = isqrtInt(sunR * sunR - delta * delta);
        if (half <= 0) continue;

        // Two incommensurate rates, not one. A single sine gives gaps at
        // a perfectly fixed pitch, which the eye reads as banding --
        // regular stripes rather than water. Summing a second, unrelated
        // frequency (and a different time rate) means the pattern never
        // repeats over the surface. They also open up toward the viewer,
        // where the water is choppier.
        const int gap = isin256((uint16_t)((dy * 646683) / seaH - t190))                  // d x 62
                      + (isin256((uint16_t)((dy * 239899) / seaH + t310)) * 141) / 256;   // 0.55, d x 23
        if (gap > 13 - (dy * 102) / seaH) continue;                                       // 0.05 - d x 0.40

        const int wob = (isin256((uint16_t)((dy * 114734) / seaH + t260)) * (512 + (dy * 2816) / seaH)     // d x 11, 2 + 11d
                       + isin256((uint16_t)((dy * 281620) / seaH - t153)) * (256 + (dy * 1152) / seaH))    // d x 27, 1 + 4.5d
                        / 65536;

        // Blended over the water colour for this row, not over a flat
        // dark: reflected light sits *in* the surface. Blending the
        // sun's yellows against near-black was turning them olive.
        const uint8_t a = (uint8_t)(228 - (dy * 128) / seaH);
        const uint16_t c = blend(waterC, sunBandColorAt(delta < 0 ? -delta : delta, sunR), a);

        int x0 = sunCx - half + wob;
        int xs = x0 < 0 ? 0 : x0;
        int xe = x0 + half * 2; if (xe > w) xe = w;
        if (xe > xs) t.drawFastHLine(xs, y, xe - xs, c);
    }

    SP_MARK(4);
    // ---- grid ------------------------------------------------------
    // Rungs only. The converging lines to the vanishing point were
    // fighting the reflection: they cut across the sun's bands and
    // reasserted a hard flat plane exactly where the water was doing
    // the work of looking like a surface. The scrolling rungs alone
    // still give the floor motion and depth.
    const uint16_t gridCol = blend(BG, CYAN, 70);
    const uint32_t period = 1100;
    float basePhase = (float)(now % period) / (float)period;
    for (int i = 0; i < 7; i++) {
        float tt = fmodf(basePhase + (float)i / 7.0f, 1.0f);
        int y = yHoriz + (int)(tt * tt * seaH);
        if (y <= yHoriz || y >= yBottom) continue;
        uint8_t fade = (uint8_t)(70 + tt * 185);   // brighter as it nears the viewer
        t.drawFastHLine(0, y, w, blend(BG, gridCol, fade));
    }
    SP_MARK(5);
#if SQW_SYNTH_PROFILE
    if (++s_spN == 32) {
        Serial.printf("[synth] us/frame: sky+stars %lu  sun %lu  ridge %lu  birds %lu  water %lu  grid %lu  (sun r %d, sky %d, sea %d)\n",
                      s_sp[0] / 32, s_sp[1] / 32, s_sp[2] / 32, s_sp[3] / 32, s_sp[4] / 32, s_sp[5] / 32, sunR, skyH, seaH);
        memset(s_sp, 0, sizeof s_sp); s_spN = 0;
    }
#endif
}

void drawGlitchText(TFT_eSPI& t, int y, const char* text,
                    uint16_t color, uint32_t now) {
    int8_t jitter = (int8_t)((now / 150) % 3) - 1;  // -1, 0, +1
    int w = t.width();
    t.setTextSize(1);
    t.setTextColor(color, BG);
    int tw = t.textWidth(text);
    t.setCursor((w - tw) / 2 + jitter * 2, y);
    t.print(text);
}

// ---- the entry PotsWatch's screens call -----------------------------------
// Single place that maps Settings::background() onto a renderer. Adapted from
// PotsWatch's drawActiveBackground(): the motion factor is computed only on an
// advancing call, so the same logical frame renders identically in every
// framebuffer window, and buffers are handed back the moment another
// background is drawn.
void draw_active_background(TFT_eSPI& t, uint32_t now, int yStart, int yEnd,
                            const DetectionEngine& eng, bool advance) {
  {
    static uint32_t last = 0;
    if (advance) {
      const uint32_t dt = last ? now - last : ANIM_REF_MS;
      last = now;
      float k = static_cast<float>(dt) / static_cast<float>(ANIM_REF_MS);
      if (k > 3.0f) k = 3.0f;
      s_animK = k;
    } else {
      s_animK = 0.0f;
    }
  }
  const Settings::Background bgNow = Settings::background();
  if (bgNow != Settings::Background::FIRE)     releaseFire();
  if (bgNow != Settings::Background::DIGITAL)  releaseRain();
  if (bgNow != Settings::Background::TERMINAL) releaseTerm();
  switch (Settings::background()) {
    case Settings::Background::STARFIELD:  drawStarfield(t, now, yStart, yEnd); break;
    case Settings::Background::TOASTERS:   drawFlyingToasters(t, now, yStart, yEnd); break;
    case Settings::Background::AQUARIUM:   drawAquarium(t, now, yStart, yEnd); break;
    case Settings::Background::TERMINAL:   drawTerminalLog(t, now, yStart, yEnd); break;
    case Settings::Background::FIREFLIES:  drawFireflies(t, now, yStart, yEnd); break;
    case Settings::Background::FIRE:       drawFire(t, now, yStart, yEnd); break;
    case Settings::Background::SNOWFALL:   drawSnowfall(t, now, yStart, yEnd); break;
    case Settings::Background::SPECTRUM:   drawGibson(t, now, yStart, yEnd, eng); break;
    case Settings::Background::SYNTHWAVE:  drawSynthwave(t, now, yStart, yEnd); break;
    // A fill, not a skip: every screen relies on the backdrop to erase the
    // previous frame (Potsy and the counters stopped clearing their own
    // footprints once the background started repainting the whole band).
    case Settings::Background::BLACK:      t.fillRect(0, yStart, t.width(), yEnd - yStart, BG); break;
    default:                               drawDigitalRain(t, now, yStart, yEnd, advance); break;
  }
}

// The background arena itself, plus the one accessor every draw*() uses.
namespace bgst_rain { struct State; }
namespace bgst_stars { struct State; }
namespace bgst_toast { struct State; }
namespace bgst_aqua { struct State; }
namespace bgst_flies { struct State; }
namespace bgst_fire { struct State; }
namespace bgst_snow { struct State; }
namespace bgst_gib { struct State; }

template <typename T> constexpr size_t bgMaxSize() { return sizeof(T); }
template <typename T, typename U, typename... R> constexpr size_t bgMaxSize() {
  return sizeof(T) > bgMaxSize<U, R...>() ? sizeof(T) : bgMaxSize<U, R...>();
}

static uint8_t s_bgOwner = BGS_NONE;

template <typename T> static T& bgState(uint8_t id) {
  static_assert(sizeof(T) <= BG_ARENA_BYTES, "background state outgrew the arena -- raise BG_ARENA_BYTES");
  static_assert(alignof(T) <= 8, "background state needs more alignment than the arena has");
  static_assert(std::is_trivially_destructible<T>::value, "the arena never runs destructors");
#if !BG_STATIC_BUFFERS
  if (!bgArena) bgArena = new uint8_t[BG_ARENA_BYTES];  // wide boards: one allocation, app lifetime
#endif
  if (s_bgOwner != id) {
    new (bgArena) T();
    s_bgOwner = id;
  }
  return *reinterpret_cast<T*>(bgArena);
}

}  // namespace Theme

namespace potsy_glue {

bool paint_scene(hg::Canvas& c, int x, int y, int w, int h, uint32_t now_ms) {
  (void)x;
  (void)w;
  // One logical frame can be drawn in several framebuffer windows (the
  // LCDWIKI ES3C28P keeps a 120-row band). The scenes are stateful, so a
  // window is never rendered from the live scene state a second time: the
  // frame is drawn once, in full, into a cached panel image and each window
  // blits its own rows out of it. That makes every window show the same
  // frame (no seam row) and renders the scene once per frame instead of once
  // per band. Boards whose framebuffer holds the whole panel draw directly.
  static uint32_t last_now = 0;
  static bool started = false;
  const bool advance = !started || now_ms != last_now;
  started = true;
  last_now = now_ms;
  static DetectionEngine engine;
  s_sceneNow = now_ms;

  const int cw = c.width(), ch = c.height();
  const int y0 = c.clip_y0(), y1 = c.clip_y1();
  const bool banded = (y0 > 0 || y1 < ch);
  if (!banded) {
    TFT_eSPI t(&c);
    Theme::draw_active_background(t, now_ms, y, y + h, engine, advance);
    return true;
  }
  static uint16_t* cache = nullptr;
  static int cacheW = 0, cacheH = 0;
  if (cw != cacheW || ch != cacheH) {
    if (cache) free(cache);
    cache = static_cast<uint16_t*>(malloc(static_cast<size_t>(cw) * ch * sizeof(uint16_t)));
    cacheW = cw;
    cacheH = ch;
  }
  if (!cache) {  // no room for the frame cache: draw the band directly
    TFT_eSPI t(&c);
    Theme::draw_active_background(t, now_ms, y, y + h, engine, advance);
    return true;
  }
  if (advance) {
    hg::Canvas cc(cache, cw, ch, false);
    cc.fill_rect(0, 0, cw, ch, Theme::BG);  // no ghost pixels from a scene that skips any
    TFT_eSPI t(&cc);
    Theme::draw_active_background(t, now_ms, y, y + h, engine, true);
  }
  const int a = y0 < 0 ? 0 : y0, b = y1 > ch ? ch : y1;
  if (b > a) c.blit(0, a, cw, b - a, cache + static_cast<size_t>(a) * cw);
  return true;
}

}  // namespace potsy_glue
