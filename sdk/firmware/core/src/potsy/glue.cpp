// Potsy port: glue implementation. The only state held here is the `advance`
// guard, which keeps his state machine advancing exactly once per frame even
// when a banded framebuffer calls draw_hero once per window.
#include "potsy_glue.hpp"

#include "potsy.h"
#include "settings.h"
#include "TFT_eSPI.h"
#include "fast_sprite.h"
#include <cmath>

// The frame sprite fast path is off in this port (see fast_sprite.h).
FastSprite* g_frameSprite = nullptr;

namespace potsy_glue {

// The fork's cosmetics are free from the first boot: the outfit cycle in the
// settings menu and the persona message from Hermes must be able to pick any
// costume. PotsCharm gates outfits behind lifetime stats; seeding the master
// unlock once, before the first prefs load, lifts that gate without touching
// the vendored potsy.cpp. Idempotent: written only while the key is absent.
void seed_unlock() {
  static bool seeded = false;
  if (!seeded) {
    seeded = true;
    if (!potsy_prefs::read("allOutfits")) potsy_prefs::write("allOutfits", "1");
  }
}

void set_storage(hg::Storage* store) {
  potsy_prefs::use_storage(store);
  // Before the first prefs load: Potsy's loadPrefs runs after App's constructor
  // (trigger BOOTED), so seeding here lands in RAM on the very first boot.
  seed_unlock();
}


// ---- Animated backgrounds ---------------------------------------------------
// The scenes themselves live in potswatch_bg.cpp: they are PotsWatch-CYD's
// renderers, ported whole (digital rain, starfield, flying toasters, aquarium,
// terminal log, fireflies, fire, snowfall, the Gibson corridor and the
// synthwave sunset). paint_scene() is the one entry here; it draws into this
// port's canvas through the TFT_eSPI shim and advances the scenes' state once
// per logical frame, so a banded framebuffer renders the same frame in every
// window.
bool paint_background(hg::Canvas& c, int x, int y, int w, int h, uint32_t now_ms) {
  return paint_scene(c, x, y, w, h, now_ms);
}

void cycle_background() {
  const uint8_t next = (static_cast<uint8_t>(Settings::background()) + 1) % Settings::BACKGROUND_COUNT;
  Settings::setBackground(next);
}

void select_background(uint8_t value) { Settings::setBackground(value); }

bool background_is_rain() { return Settings::background() == Settings::Background::DIGITAL; }

void cycle_outfit(bool forward) {
  seed_unlock();
  if (forward) Potsy::cycleOutfit();
  else Potsy::cyclePrevOutfit();
}

void select_outfit(uint8_t index) { seed_unlock(); Potsy::selectOutfit(index); }

// The character's own behaviour, from the persona message or the settings menu.
// The tempo is applied to Potsy immediately (he caches his durations at run
// time), so a change is visible without a reboot.
void select_banter(uint8_t level) { Settings::setBanter(level); }
void select_tempo(uint8_t pct) {
  Settings::setTempoPct(pct);
  Potsy::setTempo(Settings::currentTempo());
}
void select_mini(bool on) { Settings::setMini(on); }
bool mini_on_clock() { return Settings::miniOnClock(); }
uint8_t tempo_percent() { return Settings::currentTempo(); }
const char* banter_label() {
  const bool ru = Settings::lang() != 0;
  switch (Settings::banter()) {
    case 0:  return ru ? "Тихий" : "Quiet";
    case 2:  return ru ? "Болтливый" : "Talkative";
    default: return ru ? "Обычный" : "Normal";
  }
}
const char* mini_label() {
  const bool ru = Settings::lang() != 0;
  return Settings::miniOnClock() ? (ru ? "На часах" : "On the clock")
                                 : (ru ? "Скрыт" : "Hidden");
}

const char* outfit_label() { return Potsy::outfitName(); }

// The background's own name, for the settings row: the fills look alike,
// so the row body must name the value.
const char* background_label() {
  const bool ru = Settings::lang() != 0;
  switch (Settings::background()) {
    case Settings::Background::DIGITAL:    return ru ? "ЦИФРОВОЙ ДОЖДЬ" : "DIGITAL RAIN";
    case Settings::Background::STARFIELD:  return ru ? "ЗВЁЗДЫ" : "STARFIELD";
    case Settings::Background::TOASTERS:   return ru ? "ТОСТЕРЫ" : "FLYING TOASTERS";
    case Settings::Background::FIREFLIES:  return ru ? "СВЕТЛЯЧКИ" : "FIREFLIES";
    case Settings::Background::BLACK:      return ru ? "ЧЁРНЫЙ" : "BLACK";
    case Settings::Background::AQUARIUM:   return ru ? "АКВАРИУМ" : "AQUARIUM";
    case Settings::Background::TERMINAL:   return ru ? "ТЕРМИНАЛ" : "TERMINAL LOG";
    case Settings::Background::FIRE:       return ru ? "ОГОНЬ" : "FIRE";
    case Settings::Background::SNOWFALL:   return ru ? "СНЕГ" : "SNOWFALL";
    case Settings::Background::SPECTRUM:   return ru ? "ГИБСОН" : "THE GIBSON";
    case Settings::Background::SYNTHWAVE:  return ru ? "СИНТВЕЙВ" : "SYNTHWAVE";
    default:                               return ru ? "ЦИФРОВОЙ ДОЖДЬ" : "DIGITAL RAIN";
  }
}

void draw_hero(hg::Canvas& c, int cx, int top_y, int avail_h, uint32_t now_ms, bool talking,
               int8_t work, bool listening, int bubble_rise) {
  static uint32_t last_now = 0;
  seed_unlock();

  // tick() may be called several times per logical frame (one per framebuffer
  // window): state mutation only on the first call with a new `now`.
  const bool advance = now_ms != last_now;
  last_now = now_ms;

  TFT_eSPI t(&c);
  Potsy::setExternalTalking(talking);
  // The task the request is running, as the App mapped it: his work pool owns
  // the pose machine while it is set, and the idle roll stands down (potsy.cpp).
  Potsy::setWork(work > 0 ? static_cast<uint8_t>(work) : 0);
  // The mic is open: he leans in and holds, and nothing else plays over it.
  Potsy::setListening(listening);
  // The conversation layout pins his own chatter bubble just under the top bar.
  Potsy::setBubbleRiseTo(bubble_rise);
  // No external bubble feed on purpose: the recognized request and the agent's
  // reply are shown in the caption band below him, and feeding them here made
  // his bubble flicker with every streamed chunk. The bubble above his head
  // carries only his own idle chatter (his pools, picked by his state machine).
  Potsy::tick(t, cx, top_y, avail_h, now_ms, advance, 0.5f);
  Potsy::setBubbleRiseTo(-1);
}

void draw_mini_hero(hg::Canvas& c, int cx, int top_y, int avail_h, uint32_t now_ms) {
  static uint32_t last_now = 0;
  // The clock repaints every frame now that he is animated, but it still
  // renders through the banded framebuffer: state advances exactly once per
  // logical frame (same guard draw_hero() uses).
  const bool advance = now_ms != last_now;
  last_now = now_ms;
  TFT_eSPI t(&c);
  // A full tick() — the whole pose machine, so the clock cameo bounces,
  // stretches and reacts like the hero band's Potsy — with his speech
  // bubble held off: the clock wants him moving, not talking, and a
  // chatter bubble would sit right on top of the time and the date.
  Potsy::holdBubble(true);
  Potsy::tick(t, cx, top_y, avail_h, now_ms, advance, 0.5f,
              /*scanningFx=*/false, /*wanderRangePx=*/avail_h / 3);
  Potsy::holdBubble(false);
}

}  // namespace potsy_glue