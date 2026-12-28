// Ember: a three-button colour interface for the FNIRSI HS-02A.
//
// Everything the user sees lives in this file. One state machine (Mode) decides what the
// buttons do, what the heater is asked for and which screen is drawn. Temperatures are kept
// in Celsius everywhere; Fahrenheit is only a way of printing them.
#include "EmberUI.hpp"
#ifdef EMBER_UI
#include "BSP.h"
#include "Buttons.hpp"
#include "EmberFont.hpp"
#include "LCD.hpp"
#include "LoadMeter.hpp"
#include "Settings.h"
#include "TipThermoModel.h"
#include "cmsis_os.h"
#include "main.hpp"
#include "power.hpp"
#include <string.h>

extern uint8_t heaterThermalRunawayCounter;
extern uint8_t hs02UnknownI2C;
extern volatile bool     hs02Dropped;
extern volatile int16_t  hs02Accel[3];
extern volatile uint8_t  hs02RawDuty;
// Provided by the HS-02 BSP
void     hs02SetPDVoltage(uint8_t index);
void     hs02SetBuzzerVolume(uint8_t level);
bool     hs02ShortLatched();
void     hs02ClearShort();
void     hs02LogWrite(uint8_t type, uint8_t value);
uint32_t hs02LogLast();

namespace Ember {
State               s;
uint8_t             fb[160 * 80 / 2];
volatile TickType_t lastFrame      = 0;
volatile uint16_t   forceX10Watts  = 0;
volatile bool       rawTemperature = false;
volatile bool       sagging        = false;

enum LogType : uint8_t { LogIdle = 1, LogHeating = 2, LogAdapt = 3 };

// ---- colours -----------------------------------------------------------------------------
enum Colour : uint8_t { K = 0, W = 1, O = 2, G = 3, R = 4 };
const uint16_t palette[16] = {
    0x0000, 0xFFFF, 0xFBC3, 0x9CF3, 0xB0A3, // black, white, orange, grey, red
    0x5ACB, 0xAD55,                         // white over black, 1/3 and 2/3
    0x5942, 0xAAA2,                         // orange over black
    0x3186, 0x6B4D,                         // grey over black
    0xCB0C, 0xE596,                         // white over red
    0, 0, 0};

static uint8_t blend(uint8_t fg, uint8_t bg, uint8_t level) {
  if (level == 3) {
    return fg;
  }
  if (bg == O) {
    return level == 1 ? 8 : 7; // black over orange is the orange ramp backwards
  }
  if (bg == R) {
    return 10 + level;
  }
  return (fg == W ? 4 : fg == O ? 6 : 8) + level;
}

static inline void pixel(int16_t x, int16_t y, uint8_t c) {
  if (x < 0 || y < 0 || x >= 160 || y >= 80) {
    return;
  }
  uint8_t &b = fb[y * 80 + x / 2];
  b          = (x & 1) ? (b & 0x0F) | (c << 4) : (b & 0xF0) | c;
}

static void rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c) {
  for (int16_t j = y; j < y + h; j++) {
    for (int16_t i = x; i < x + w; i++) {
      pixel(i, j, c);
    }
  }
}

static void box(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c) {
  rect(x, y, w, 1, c);
  rect(x, y + h - 1, w, 1, c);
  rect(x, y, 1, h, c);
  rect(x + w - 1, y, 1, h, c);
}

// ---- text --------------------------------------------------------------------------------
static uint16_t nextChar(const char *&p) {
  const uint8_t a = (uint8_t)*p++;
  if (a < 0x80) {
    return a;
  }
  if (a < 0xE0) {
    return ((a & 0x1F) << 6) | ((uint8_t)*p++ & 0x3F);
  }
  uint16_t cp = (a & 0x0F) << 12;
  cp |= ((uint8_t)*p++ & 0x3F) << 6;
  return cp | ((uint8_t)*p++ & 0x3F);
}

static const Glyph *find(const Font &f, uint16_t cp) {
  int16_t lo = 0, hi = f.count - 1;
  while (lo <= hi) {
    const int16_t mid = (lo + hi) / 2;
    if (f.glyphs[mid].cp == cp) {
      return &f.glyphs[mid];
    }
    if (f.glyphs[mid].cp < cp) {
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  return nullptr;
}

static void drawGlyph(const Font &f, const Glyph &g, int16_t x, int16_t y, uint8_t fg, uint8_t bg) {
  const uint8_t *bits = f.bits + g.off;
  uint16_t       n    = 0;
  for (uint8_t j = 0; j < g.h; j++) {
    for (uint8_t i = 0; i < g.w; i++, n++) {
      const uint8_t level = (bits[n / 4] >> ((n % 4) * 2)) & 3;
      if (level) {
        pixel(x + g.x + i, y + g.y + j, blend(fg, bg, level));
      }
    }
  }
}

static int16_t width(const Font &f, const char *t) {
  int16_t w = 0;
  while (*t) {
    const Glyph *g = find(f, nextChar(t));
    w += g ? g->adv : 0;
  }
  return w;
}

// y is the baseline
static int16_t text(const Font &f, int16_t x, int16_t y, const char *t, uint8_t fg, uint8_t bg = K) {
  while (*t) {
    const Glyph *g = find(f, nextChar(t));
#ifdef HOST
    extern int missingGlyphs;
    missingGlyphs += !g;
#endif
    if (g) {
      drawGlyph(f, *g, x, y, fg, bg);
      x += g->adv;
    }
  }
  return x;
}
static void textR(const Font &f, int16_t x, int16_t y, const char *t, uint8_t fg, uint8_t bg = K) { text(f, x - width(f, t), y, t, fg, bg); }
static void textC(const Font &f, int16_t x, int16_t y, const char *t, uint8_t fg, uint8_t bg = K) { text(f, x - width(f, t) / 2, y, t, fg, bg); }

struct Str { // small fixed string builder, no heap and no printf
  char    c[52]; // Cyrillic takes two bytes a letter
  uint8_t n = 0;
  Str() { c[0] = 0; }
  Str &add(const char *t) {
    while (*t && n < sizeof(c) - 1) {
      c[n++] = *t++;
    }
    if (*t) { // did not fit: never leave half of a character behind
      while (n && ((uint8_t)c[n - 1] & 0xC0) == 0x80) {
        n--;
      }
      if (n && (uint8_t)c[n - 1] >= 0xC0) {
        n--;
      }
    }
    c[n] = 0;
    return *this;
  }
  Str &num(uint16_t v) {
    char    d[6];
    uint8_t k = 0;
    do {
      d[k++] = '0' + v % 10;
      v /= 10;
    } while (v);
    while (k && n < sizeof(c) - 1) {
      c[n++] = d[--k];
    }
    c[n] = 0;
    return *this;
  }
};

// ---- settings ----------------------------------------------------------------------------
static uint16_t    get(SettingsOptions o) { return getSettingValue(o); }
static void        set(SettingsOptions o, uint16_t v) { setSettingValue(o, v); }
static const char *T(const char *uk, const char *en) { return get(EmberLanguage) ? en : uk; }
static uint16_t    toUnit(uint16_t c) { return get(TemperatureInF) ? (c * 9 + 2) / 5 + 32 : c; }
static Str         deg(uint16_t c) { return Str().num(toUnit(c)).add("°"); }
static Str         mins(uint16_t m) { return m ? Str().num(m).add(T(" хв", " min")) : Str().add(T("вимк", "off")); }
static Str         wattStr(uint16_t w) { return Str().num(w).add(T(" Вт", " W")); }
static Str         secStr(uint16_t v) { return Str().num(v).add(T(" с", " s")); }
static Str         fixed(uint32_t v, uint8_t digits) { // v is in tenths or hundredths
  const uint8_t d = digits == 2 ? 100 : 10;
  Str           t = Str().num(v / d).add(".");
  if (digits == 2 && v % d < 10) {
    t.add("0");
  }
  return t.num(v % d);
}
static Str clock(uint32_t sec) { // 12:34 or 1:12:34
  Str t;
  if (sec >= 3600) {
    t.num(sec / 3600).add(sec / 60 % 60 < 10 ? ":0" : ":");
  }
  return t.num(sec / 60 % 60).add(sec % 60 < 10 ? ":0" : ":").num(sec % 60);
}
static Str whStr(uint32_t hundredths) { return (hundredths < 10000 ? fixed(hundredths / 10, 1) : Str().num(hundredths / 100)).add(T(" Вт·год", " Wh")); }
static Str         voltStr(uint16_t v) { return Str().num(v).add(T(" В", " V")); }

static const uint8_t VOLTS[4] = {9, 12, 15, 20};
struct Range {
  SettingsOptions opt;
  uint16_t        min, max;
  uint8_t         step; // 0: use the user's temperature step
  bool            canBeOff;
};
static Range range(Item k) {
  switch (k) {
  case P0:
    return {EmberPreset1, 100, 450, 0, false};
  case P1:
    return {EmberPreset2, 100, 450, 0, false};
  case P2:
    return {EmberPreset3, 100, 450, 0, false};
  case BOOST:
    return {BoostTemp, 250, 450, 5, true};
  case STEP:
    return {TempChangeShortStep, 1, 50, 1, false};
  case VOLT:
    return {EmberPDVoltage, 0, 3, 1, false};
  case LIMIT:
    return {PowerLimit, 10, 100, 1, false};
  case SLEEPMIN:
    return {EmberSleepMin, 1, 60, 1, true};
  case OFFMIN:
    return {EmberOffMin, 1, 60, 1, true};
  case SLEEPT:
    return {SleepTemp, 100, 200, 5, false};
  case LANG:
    return {EmberLanguage, 0, 1, 1, false};
  case HAND:
    return {OrientationMode, 0, 1, 1, false};
  case UNIT:
    return {TemperatureInF, 0, 1, 1, false};
  case VOL:
    return {EmberVolume, 1, 10, 1, true};
  case BMAX:
    return {EmberBoostSec, 10, 120, 5, true};
  case TIP:
    return {EmberTip, 0, 3, 1, false};
  case SAG:
    return {EmberSag, 0, 1, 1, false};
  case SENS:
    return {Sensitivity, 1, 9, 1, false};
  case VIEW:
    return {EmberView, 0, 1, 1, false};
  default:
    return {DisplayBrightness, 1, 10, 1, false};
  }
}

// Picked from a few boxes instead of being counted up and down
static bool isChoice(Item k) { return k == VOLT || (k >= LANG && k <= UNIT) || k == TIP || k == SAG || k == VIEW; }
static bool hasValue(Item k) { return !(k == CALIB || k == ADAPT || k == RESET || k == ABOUT || k == TIPTEST || k == STATS || k == SERVICE); }

// Calibration points belong to the tip profile
static SettingsOptions calOpt(uint8_t i) {
  const uint8_t tip = get(EmberTip);
  return (SettingsOptions)(tip == 0 ? EmberCal1 + i : EmberCalB + (tip - 1) * 3 + i);
}
static SettingsOptions refOpt() { return (SettingsOptions)(EmberRef1 + get(EmberTip)); }

static uint16_t clamp(int32_t v, int32_t a, int32_t b) { return v < a ? a : v > b ? b : v; }
static uint16_t stepped(uint16_t v, int8_t dir, const Range &r) {
  const uint8_t st = r.step ? r.step : get(TempChangeShortStep);
  if (r.canBeOff) {
    if (v == 0) {
      return dir > 0 ? r.min : 0;
    }
    if (dir < 0 && v <= r.min) {
      return 0;
    }
  }
  return clamp((int32_t)v + dir * st, r.min, r.max);
}

static const Item    CATS[4][10] = {{P0, P1, P2, BOOST, BMAX, STEP, TIP, CALIB, TIPTEST},
                                    {VOLT, LIMIT, ADAPT, SAG},
                                    {SLEEPMIN, OFFMIN, SLEEPT, SENS},
                                    {LANG, HAND, UNIT, VOL, BRIGHT, VIEW, STATS, SERVICE, RESET, ABOUT}};
static const uint8_t CAT_LEN[4] = {9, 4, 4, 10};

static const char *itemName(Item k) {
  switch (k) {
  case P0:
    return T("Пресет 1", "Preset 1");
  case P1:
    return T("Пресет 2", "Preset 2");
  case P2:
    return T("Пресет 3", "Preset 3");
  case BOOST:
    return T("Буст", "Boost");
  case STEP:
    return T("Крок", "Step");
  case CALIB:
    return T("Калібрування", "Calibration");
  case VOLT:
    return T("Напруга PD", "PD voltage");
  case LIMIT:
    return T("Ліміт", "Power limit");
  case ADAPT:
    return T("Автопідбір", "Auto-tune");
  case SLEEPMIN:
    return T("Заснути через", "Sleep after");
  case OFFMIN:
    return T("Вимкнути через", "Turn off after");
  case SLEEPT:
    return T("Температура сну", "Sleep temp");
  case LANG:
    return T("Мова", "Language");
  case HAND:
    return T("Рука", "Hand");
  case UNIT:
    return T("Одиниці", "Units");
  case VOL:
    return T("Звук", "Sound");
  case BMAX:
    return T("Ліміт бусту", "Boost limit");
  case TIP:
    return T("Жало", "Tip");
  case TIPTEST:
    return T("Перевірка жала", "Tip check");
  case SAG:
    return T("Слабкий блок", "Weak charger");
  case SENS:
    return T("Чутливість руху", "Motion sense");
  case VIEW:
    return T("Екран", "Screen");
  case STATS:
    return T("Статистика", "Statistics");
  case SERVICE:
    return T("Сервіс", "Service");
  case BRIGHT:
    return T("Яскравість", "Brightness");
  case RESET:
    return T("Скинути все", "Factory reset");
  default:
    return T("Про паяльник", "About");
  }
}

static Str itemValue(Item k) {
  if (!hasValue(k)) {
    return Str();
  }
  const uint16_t v = get(range(k).opt);
  switch (k) {
  case P0:
  case P1:
  case P2:
  case SLEEPT:
    return deg(v);
  case BOOST:
    return v ? deg(v) : mins(0);
  case STEP:
    return Str().num(v).add("°");
  case VOLT:
    return voltStr(VOLTS[v]);
  case LIMIT:
    return wattStr(v);
  case SLEEPMIN:
  case OFFMIN:
    return mins(v);
  case LANG:
    return Str().add(T("УКР", "ENG"));
  case HAND:
    return Str().add(v ? T("ліва", "left") : T("права", "right"));
  case UNIT:
    return Str().add(v ? "°F" : "°C");
  case VOL:
    return v ? Str().num(v) : mins(0);
  case BMAX:
    return v ? secStr(v) : mins(0);
  case TIP:
    return Str().num(v + 1);
  case SAG:
    return Str().add(v ? T("так", "yes") : T("ні", "no"));
  case VIEW:
    return Str().add(v ? T("графік", "graph") : T("звичайний", "normal"));
  default:
    return Str().num(v);
  }
}

static const char *catName(uint8_t c) {
  switch (c) {
  case 0:
    return T("Паяння", "Soldering");
  case 1:
    return T("Живлення", "Power");
  case 2:
    return T("Сон", "Sleep");
  default:
    return T("Система", "System");
  }
}

static const uint16_t TEST_MAX_C   = 60; // the resistance depends on temperature, so tips are compared cold
static const uint16_t HANDLE_MAX_C = 75; // the processor in the handle; it idles at about 42
static const uint16_t HANDLE_OK_C  = 65;
static void           sensorStr(Str &v);

// ---- drawing -----------------------------------------------------------------------------
static void header(const char *title, const char *right, uint8_t ink = W, uint8_t accent = O, uint8_t muted = G, uint8_t bg = K) {
  text(fontS, 5, 10, title, ink, bg);
  textR(fontS, 155, 10, right, muted, bg);
  rect(0, 13, 160, 1, accent);
}

static void chips() {
  const uint8_t         active  = get(EmberPresetActive);
  const SettingsOptions opts[3] = {EmberPreset1, EmberPreset2, EmberPreset3};
  for (uint8_t i = 0; i < 3; i++) {
    const bool on = i == active && get(SolderingTemp) == get(opts[i]);
    const int  x  = 67 + i * 14;
    if (on) {
      rect(x, 1, 12, 11, O);
    }
    textC(fontS, x + 6, 10, Str().num(i + 1).c, on ? K : G, on ? O : K);
  }
}

// ---- history and totals ------------------------------------------------------------------
static const uint8_t  HIST = 138; // one point every 0.2 s
static uint16_t       histT[HIST];
static uint8_t        histW[HIST];
static uint8_t        histAt; // the oldest point, 0 means empty
static uint32_t       sessionMs, sessionCWh;

static bool isMain(Mode m) { return m == Mode::Standby || m == Mode::Work || m == Mode::Boost || m == Mode::Sleep; }

static void drawSession(int16_t y, uint8_t ink, uint8_t bg) {
  text(fontS, 5, y, clock(sessionMs / 1000).c, ink, bg);
  textR(fontS, 155, y, whStr(sessionCWh).c, ink, bg);
}

static uint16_t activeTarget() {
  const uint16_t t = get(SolderingTemp), sl = get(SleepTemp);
  return s.mode == Mode::Boost ? get(BoostTemp) : s.mode == Mode::Sleep ? (sl < t ? sl : t) : t;
}
static const char *modeTitle() {
  switch (s.mode) {
  case Mode::Boost:
    return T("БУСТ", "BOOST");
  case Mode::Sleep:
    return T("Сон", "Sleep");
  case Mode::Standby:
    return T("Готовий", "Ready");
  default:
    return s.cur + 5 < activeTarget() ? T("Нагрів", "Heating") : T("Паяння", "Soldering");
  }
}

static void drawGraph() {
  const uint16_t target = activeTarget();
  const bool     hot    = s.mode != Mode::Standby;
  header(modeTitle(), voltStr((s.voltsX10 + 5) / 10).c, s.mode == Mode::Boost ? O : W, O, sagging ? O : G);
  if (s.mode == Mode::Standby || s.mode == Mode::Work) {
    chips();
  }
  const int16_t x = text(fontL, 4, 30, deg(s.cur).c, W);
  text(fontS, x + 5, 30, deg(target).c, O);
  textR(fontS, 155, 30, wattStr(s.watts).c, W);
  drawSession(41, G, K);

  // Scale: everything on screen plus the target, at least 40 degrees tall
  int32_t lo = s.cur, hi = s.cur;
  for (uint8_t i = 0; i < HIST; i++) {
    const uint16_t t = histT[i];
    if (t) {
      lo = t < lo ? t : lo;
      hi = t > hi ? t : hi;
    }
  }
  if (hot) {
    lo = target < lo ? target : lo;
    hi = target > hi ? target : hi;
  }
  hi = (hi + 14) / 10 * 10;
  lo = lo < 5 ? 0 : (lo - 5) / 10 * 10;
  if (hi - lo < 40) {
    lo = hi > 40 ? hi - 40 : 0;
    hi = lo + 40;
  }
  const int16_t top = 45, bottom = 78;
  auto          at  = [&](int32_t t) -> int16_t { return bottom - (t - lo) * (bottom - top) / (hi - lo); };
  textR(fontS, 158, top + 7, Str().num(toUnit(hi)).c, G);
  textR(fontS, 158, bottom, Str().num(toUnit(lo)).c, G);
  int16_t prev = -1;
  for (uint8_t i = 0; i < HIST; i++) {
    const uint8_t  k = (histAt + i) % HIST;
    const uint16_t t = histT[k];
    const int16_t  h = histW[k] * (bottom - top) / 100;
    rect(i, bottom + 1 - h, 1, h, 7);
    if (hot && i % 4 < 2) {
      pixel(i, at(target), O);
    }
    if (!t) {
      prev = -1;
      continue;
    }
    const int16_t y = at(t), from = prev < 0 ? y : prev;
    rect(i, y < from ? y : from, 1, (y < from ? from - y : y - from) + 1, W);
    prev = y;
  }
}

static void drawService() {
  const bool hot = s.mode != Mode::Standby;
  header(itemName(SERVICE), hot ? modeTitle() : T("OK гріти", "OK heat"), W, O, hot ? O : G);
  auto cell = [](uint8_t col, uint8_t row, const char *name, const char *value) {
    const int16_t x = col ? 84 : 5, y = 26 + row * 13;
    text(fontS, x, y, name, G);
    textR(fontS, x + 71, y, value, W);
  };
  cell(0, 0, T("Напруга", "Voltage"), fixed(s.voltsX10, 1).add(T(" В", " V")).c);
  cell(1, 0, T("Струм", "Current"), fixed(s.ampsX100, 2).add(T(" А", " A")).c);
  cell(0, 1, T("Жало", "Tip"), deg(s.cur).c);
  cell(1, 1, T("Ціль", "Target"), hot ? deg(activeTarget()).c : mins(0).c);
  cell(0, 2, T("Ручка", "Handle"), deg(s.handle).c);
  cell(1, 2, T("Потужн.", "Power"), wattStr((uint32_t)s.voltsX10 * s.ampsX100 / 1000).c);
  const AccelType a = DetectedAccelerometerVersion;
  Str             name;
  sensorStr(name);
  text(fontS, 5, 65, name.c, G);
  if (a == AccelType::KXTJ3 || a == AccelType::MSA) { // 4096 counts per g
    const char *axis[3] = {"X ", "Y ", "Z "};
    for (uint8_t i = 0; i < 3; i++) {
      const int32_t g = hs02Accel[i] * 100 / 4096;
      text(fontS, 5 + i * 52, 77, Str().add(axis[i]).add(g < 0 ? "-" : "").add(fixed(g < 0 ? -g : g, 2).c).c, W);
    }
    textR(fontS, 155, 65, T("прискорення, g", "acceleration, g"), G);
  }
}

static void drawGauge() {
  const bool    boost = s.mode == Mode::Boost, sleep = s.mode == Mode::Sleep, standby = s.mode == Mode::Standby;
  const uint8_t bg = boost ? O : K, ink = boost ? K : W, acc = boost ? K : O, mut = boost ? K : G;
  if (boost) {
    rect(0, 0, 160, 80, O);
  }
  const uint16_t target = boost ? get(BoostTemp) : sleep ? get(SleepTemp) : get(SolderingTemp);
  header(modeTitle(), voltStr((s.voltsX10 + 5) / 10).c, ink, acc, sagging ? acc : mut, bg);
  if (standby || s.mode == Mode::Work) {
    chips();
  }
  text(fontX, 4, 50, deg(s.cur).c, sleep ? G : ink, bg);
  textR(fontS, 155, 28, sleep ? T("тримає", "holding") : T("ціль", "target"), mut, bg);
  textR(fontL, 155, 47, deg(target).c, acc, bg);
  drawSession(62, mut, bg);
  if (standby || sleep) {
    text(fontS, 5, 74, standby ? T("OK гріти", "OK heat") : T("Рух або кнопка", "Move or press"), W);
    textR(fontS, 155, 74, standby ? T("тримай OK: меню", "hold OK: menu") : T("будить", "to wake"), G);
    return;
  }
  const Str     w     = wattStr(s.watts);
  const int16_t right = 155 - (width(fontS, w.c) > 28 ? width(fontS, w.c) : 28) - 4;
  box(5, 67, right - 5, 7, ink);
  const uint16_t lim = get(PowerLimit) ? get(PowerLimit) : 100;
  rect(6, 68, (right - 7) * (s.watts > lim ? lim : s.watts) / lim, 5, acc);
  textR(fontS, 155, 74, w.c, ink, bg);
}

// Which motion sensor answered; the star shows that it sees movement right now
static void sensorStr(Str &v) {
  const AccelType a = DetectedAccelerometerVersion;
  if (a == AccelType::None) {
    if (hs02UnknownI2C) {
      const char hex[] = "0123456789ABCDEF";
      const char at[]  = {'?', ' ', '0', 'x', hex[hs02UnknownI2C >> 4], hex[hs02UnknownI2C & 15], 0};
      v.add(at);
    } else {
      v.add(T("немає", "none"));
    }
    return;
  }
  v.add(a == AccelType::KXTJ3 ? "KXTJ3" : a == AccelType::MSA ? "MSA311" : a == AccelType::SC7 ? "SC7A20" : "LIS");
  if (lastMovementTime && xTaskGetTickCount() - lastMovementTime < TICKS_100MS * 3) {
    v.add(" *");
  }
}

static void drawList() {
  const bool    about = s.mode == Mode::About;
  const uint8_t n     = about ? 3 : s.cat < 0 ? 4 : CAT_LEN[s.cat];
  uint8_t       first = 0;
  if (!about && s.sel > 0) {
    first = s.sel - 1;
  }
  if (first > n - 3) {
    first = n - 3;
  }
  header(about ? itemName(ABOUT) : s.cat < 0 ? T("Меню", "Menu") : catName(s.cat), about ? "" : Str().num(s.sel + 1).add("/").num(n).c);
  const bool    scroll = n > 3;
  const int16_t rw     = scroll ? 156 : 160;
  for (uint8_t i = 0; i < 3; i++) {
    const uint8_t idx = first + i;
    const bool    on  = !about && idx == s.sel;
    const int16_t y   = 14 + i * 22;
    const uint8_t fg = on ? K : W, bg = on ? O : K;
    if (on) {
      rect(0, y, rw, 22, O);
    }
    const char *name;
    Str         value;
    int16_t     x = 5;
    if (about) {
      name = i == 0 ? T("Прошивка", "Firmware") : i == 1 ? T("Датчик", "Sensor") : T("Модель", "Model");
      if (i == 1) {
        sensorStr(value);
      } else {
        value.add(i == 0 ? "Ember 0.5" : "HS-02A");
      }
    } else if (s.cat < 0) {
      name = catName(idx);
      drawGlyph(iconS, iconS.glyphs[idx], 5, y + 5, fg, bg);
      x     = 23;
      value = idx == 0 ? deg(get(SolderingTemp)) : idx == 1 ? voltStr(VOLTS[get(EmberPDVoltage)]) : idx == 2 ? mins(get(EmberSleepMin)) : Str();
    } else {
      const Item k = CATS[s.cat][idx];
      name         = itemName(k);
      value        = itemValue(k);
    }
    text(fontM, x, y + 16, name, fg, bg);
    textR(fontM, rw - 5, y + 16, value.c, fg, bg);
  }
  if (scroll) {
    rect(157, 15 + 64 * first / n, 2, 64 * 3 / n, G);
  }
}

static void drawNumber(const char *title, const char *right, const char *num, const char *lo, const char *hi, uint16_t part, uint16_t whole) {
  header(title, right);
  rect(5, 32, 9, 3, O);
  rect(146, 32, 9, 3, O);
  rect(149, 29, 3, 9, O);
  textC(fontN, 80, 47, num, W);
  text(fontS, 5, 74, lo, G);
  textR(fontS, 155, 74, hi, G);
  const int16_t a = 5 + width(fontS, lo) + 4, b = 155 - width(fontS, hi) - 4;
  rect(a, 68, b - a, 4, G);
  rect(a, 68, (b - a) * part / whole, 4, O);
}

static void drawChoice(const char *title, const char *right, const char *const *opt, uint8_t n, uint8_t on, const Font &f, const char *hint) {
  header(title, right);
  const int16_t w = (150 - 3 * (n - 1)) / n;
  for (uint8_t i = 0; i < n; i++) {
    const int16_t x = 5 + i * (w + 3);
    if (i == on) {
      rect(x, 20, w, 32, O);
    } else {
      box(x, 20, w, 32, G);
    }
    const uint8_t cap = &f == &fontV ? 8 : &f == &fontL ? 6 : 5;
    textC(f, x + w / 2, 36 + cap, opt[i], i == on ? K : W, i == on ? O : K);
  }
  text(fontS, 5, 72, hint, G);
}

static void drawEdit() {
  const Range    r    = range(s.key);
  const uint16_t v    = get(r.opt);
  const char    *save = T("OK зберегти", "OK save");
  if (s.key == VOLT) {
    const char *o[4] = {"9", "12", "15", "20"};
    return drawChoice(itemName(VOLT), save, o, 4, v, fontV, T("Міняй на холодному жалі", "Change with a cold tip"));
  }
  if (s.key == HAND) {
    const char *o[2] = {T("Ліва", "Left"), T("Права", "Right")};
    return drawChoice(itemName(HAND), save, o, 2, v ? 0 : 1, fontL, T("Перевертає екран і кнопки", "Flips screen and buttons"));
  }
  if (s.key == UNIT) {
    const char *o[2] = {"°C", "°F"};
    return drawChoice(itemName(UNIT), save, o, 2, v, fontV, T("Для всіх екранів одразу", "Applies to every screen"));
  }
  if (s.key == TIP) {
    const char *o[4] = {"1", "2", "3", "4"};
    return drawChoice(itemName(TIP), save, o, 4, v, fontV, T("Своє калібрування й еталон", "Own calibration, reference"));
  }
  if (s.key == SAG) {
    const char *o[2] = {T("Ні", "No"), T("Так", "Yes")};
    return drawChoice(itemName(SAG), save, o, 2, v, fontL, T("Менше ват, якщо просідає", "Less power if it sags"));
  }
  if (s.key == VIEW) {
    const char *o[2] = {T("Звичайний", "Normal"), T("Графік", "Graph")};
    return drawChoice(itemName(VIEW), save, o, 2, v, fontM, T("Головний екран", "Main screen"));
  }
  if (s.key == LANG) {
    const char *o[2] = {"Українська", "English"};
    return drawChoice(itemName(LANG), save, o, 2, v, fontM, T("Мова всіх екранів", "Language of every screen"));
  }
  const bool temp = s.key <= BOOST || s.key == SLEEPT;
  auto       fmt  = [&](uint16_t x) -> Str {
    if (temp) {
      return deg(x);
    }
    if (s.key == STEP) {
      return Str().num(x).add("°");
    }
    if (s.key == LIMIT) {
      return wattStr(x);
    }
    if (s.key == BMAX) {
      return secStr(x);
    }
    if (s.key == SLEEPMIN || s.key == OFFMIN) {
      return mins(x);
    }
    return Str().num(x);
  };
  const Str num = v ? fmt(v) : mins(0);
  drawNumber(itemName(s.key), save, num.c, fmt(r.min).c, fmt(r.max).c, v > r.min ? v - r.min : 0, r.max - r.min);
  if (s.key == SENS) { // tap the table and see whether this level notices it
    const bool moving = lastMovementTime && xTaskGetTickCount() - lastMovementTime < TICKS_100MS * 5;
    textC(fontS, 80, 62, moving ? T("бачу рух", "motion") : T("спокій", "still"), moving ? O : G);
  }
}

static void drawMessage(uint8_t icon, const char *title, const char *head, const char *sub, const char *hint, bool red = false) {
  const uint8_t bg = red ? R : K, mut = red ? W : G, acc = red ? W : O;
  if (red) {
    rect(0, 0, 160, 80, R);
  }
  header(title, "", W, acc, mut, bg);
  drawGlyph(iconL, iconL.glyphs[icon], 5, 19, acc, bg);
  text(fontM, 37, 31, head, W, bg);
  text(fontS, 37, 44, sub, mut, bg);
  text(fontS, 5, 74, hint, W, bg);
}

static void drawStats() {
  header(itemName(STATS), T("OK готово", "OK done"));
  auto row = [](int16_t y, const char *name, uint32_t sec, uint32_t cWh, uint8_t ink) {
    text(fontS, 5, y, name, G);
    text(fontM, 5, y + 15, clock(sec).c, ink);
    textR(fontM, 155, y + 15, whStr(cWh).c, ink);
  };
  row(26, T("Від увімкнення", "Since power-on"), sessionMs / 1000, sessionCWh, W);
  row(57, T("Усього", "Total"), get(EmberTotHours) * 3600u + get(EmberTotSec), get(EmberTotWh) * 100u + get(EmberTotCWh), O);
}

static void drawTipResult() {
  const uint16_t r = s.tipMilliohm, ref = get(refOpt());
  if (!r) {
    return drawMessage(1, itemName(TIPTEST), T("Не вийшло", "Did not work"), T("Струм не виміряно", "No current measured"), T("OK готово", "OK done"));
  }
  header(Str().add(itemName(TIP)).add(" ").num(get(EmberTip) + 1).c, T("OK готово", "OK done"));
  const int16_t x = text(fontN, 5, 47, fixed((r + 5) / 10, 2).c, W);
  text(fontM, x + 4, 47, T("Ом", "ohm"), W);
  if (ref) {
    const int32_t d = ((int32_t)r - ref) * 100 / ref, a = d < 0 ? -d : d;
    textR(fontM, 155, 31, a <= 5 ? T("Норма", "Good") : a <= 10 ? T("Зміна", "Shifted") : d > 0 ? T("Високий", "High") : T("Низький", "Low"), a <= 5 ? W : O);
    text(fontS, 5, 62, Str().add(T("Еталон ", "Reference ")).add(fixed((ref + 5) / 10, 2).c).add(T(" Ом, ", " ohm, ")).add(d < 0 ? "-" : "+").num(a).add("%").c, G);
  } else {
    text(fontS, 5, 62, T("Еталона ще немає", "No reference yet"), G);
  }
  text(fontS, 5, 76, s.refSaved ? T("Еталон збережено", "Reference saved") : T("+ зберегти як еталон", "+ save as reference"), W);
}

void draw() {
  memset(fb, 0, sizeof(fb));
  const char *fault = T("Помилка", "Fault"), *ok = T("OK готово", "OK done"), *off = T("Нагрів вимкнено", "Heater is off");
  switch (s.mode) {
  case Mode::Boot:
    textC(fontB, 80, 45, "EMBER", W);
    rect(25, 54, 110, 4, G);
    rect(100, 54, 35, 4, O);
    break;
  case Mode::Standby:
  case Mode::Work:
  case Mode::Boost:
  case Mode::Sleep:
    s.service ? drawService() : get(EmberView) ? drawGraph() : drawGauge();
    break;
  case Mode::Menu:
  case Mode::About:
    drawList();
    break;
  case Mode::Edit:
    drawEdit();
    break;
  case Mode::Calib:
    header(Str().add(itemName(CALIB)).add(T(", жало ", ", tip ")).num(get(EmberTip) + 1).c, Str().num(s.cal + 1).add("/3").c);
    text(fontS, 5, 27, T("паяльник", "iron"), G);
    textR(fontS, 155, 27, T("термометр", "meter"), G);
    text(fontC, 5, 51, deg(s.cur).c, W);
    textR(fontC, 155, 51, deg(s.meas).c, O);
    text(fontS, 5, 74, T("± як на термометрі, OK далі", "± to match meter, OK next"), W);
    break;
  case Mode::CalDone:
    drawMessage(3, itemName(CALIB), T("Відкалібровано", "Calibrated"), T("Три точки збережено", "Three points saved"), ok);
    break;
  case Mode::AdaptAsk:
    drawMessage(1, itemName(ADAPT), T("Підібрати ліміт", "Find the limit"), T("Поки блок не здасться", "Until the charger trips"), T("Не торкайся жала. OK почати", "Keep off the tip. OK start"));
    break;
  case Mode::Adapt:
    drawNumber(itemName(ADAPT), T("шукаю межу", "searching"), wattStr(s.adaptW).c, wattStr(10).c, wattStr(100).c, s.adaptW - 10, 90);
    break;
  case Mode::Adapted:
    drawMessage(3, itemName(ADAPT), Str().add(T("Ліміт ", "Limit ")).num(get(PowerLimit)).add(T(" Вт", " W")).c, T("З невеликим запасом", "With a little margin"), ok);
    break;
  case Mode::Reset: {
    const char *o[2] = {T("Ні", "No"), T("Так", "Yes")};
    drawChoice(itemName(RESET), "", o, 2, s.yes, fontL, T("Зітре всі налаштування", "Erases all settings"));
    break;
  }
  case Mode::Stats:
    drawStats();
    break;
  case Mode::TipAsk:
    if (s.cur > TEST_MAX_C) {
      drawMessage(0, itemName(TIPTEST), T("Охолодь жало", "Let the tip cool"), Str().add(T("Зараз ", "Now ")).add(deg(s.cur).c).add(T(", треба ", ", need ")).add(deg(TEST_MAX_C).c).c, T("Тримай OK: меню", "Hold OK: menu"));
    } else {
      drawMessage(0, itemName(TIPTEST), T("Опір нагрівача", "Heater resistance"), T("Жало трохи нагріється", "The tip will warm up"), T("OK виміряти", "OK measure"));
    }
    break;
  case Mode::TipTest:
    drawMessage(1, itemName(TIPTEST), T("Вимірюю", "Measuring"), T("Не торкайся жала", "Keep off the tip"), "");
    break;
  case Mode::TipResult:
    drawTipResult();
    break;
  case Mode::Stuck:
    drawMessage(2, fault, T("Не вимикається", "Heater stuck on"), T("Пробитий транзистор", "Failed transistor"), T("НЕГАЙНО від’єднай живлення", "UNPLUG THE POWER NOW"), true);
    break;
  case Mode::HotHandle:
    drawMessage(2, fault, T("Гаряча ручка", "Handle too hot"), Str().add(deg(s.handle).c).add(T(", нагрів вимкнено", ", heater is off")).c, s.handle < HANDLE_OK_C ? T("OK далі", "OK next") : T("Дай їй охолонути", "Let it cool down"), true);
    break;
  case Mode::HighV:
    drawMessage(1, fault, T("Зависока напруга", "Voltage too high"), fixed(s.voltsX10, 1).add(T(" В, нагрів вимкнено", " V, heater is off")).c, T("Заміни блок живлення", "Use another charger"), true);
    break;
  case Mode::NoTip:
    drawMessage(0, fault, T("Немає жала", "No tip"), T("Встав жало до упору", "Push the tip all the way"), T("Тримай OK: меню", "Hold OK: menu"));
    break;
  case Mode::LowV:
    drawMessage(1, fault, T("Замала напруга", "Low voltage"), Str().num(s.voltsX10 / 10).add(".").num(s.voltsX10 % 10).add(T(" В, нагрів вимкнено", " V, heater is off")).c, T("OK далі, тримай OK: меню", "OK next, hold OK: menu"));
    break;
  case Mode::Short:
    drawMessage(2, fault, T("КЗ у жалі", "Shorted tip"), off, T("Вийми жало, потім OK", "Remove the tip, then OK"), true);
    break;
  case Mode::Over:
    drawMessage(2, fault, T("Перегрів", "Overheated"), off, T("Від’єднай живлення", "Unplug the power"), true);
    break;
  case Mode::NoHeat:
    drawMessage(2, fault, T("Не гріється", "Not heating"), off, T("Перевір жало. OK далі", "Check the tip. OK next"), true);
    break;
  case Mode::Overload:
    drawMessage(1, fault, T("Блок не витягнув", "Charger gave up"), T("Живлення зникало", "The power dropped out"), T("OK: зменшити ліміт", "OK: lower the limit"));
    break;
  case Mode::Dropped:
    drawMessage(2, fault, T("Паяльник впав", "Iron dropped"), off, T("Перевір жало. OK далі", "Check the tip. OK next"), true);
    break;
  }
}

// ---- buttons and logic -------------------------------------------------------------------
static const uint32_t STUCK_MA = 1500;           // current with the heater switched off
static uint8_t        stuckFrames, highVFrames, hotFrames;
static bool           measured;                  // hs02GetLoad() brought a new cycle in this frame
static Hs02Load       load;

enum Key : uint8_t { Minus = 1, Ok = 2, Plus = 4 };
static uint16_t   backup[3]; // edited value, active target, active preset: restored on cancel
static bool       calOk;     // calibration finished, keep the points
static uint16_t   calBackup[3];
static TickType_t modeSince, stillSince, beepUntil;
static uint8_t    beeps;
static bool       ready, tipWasOut, sleepArmed;
static uint8_t    noTipFrames, lowVFrames, overFrames;
static TickType_t heatCheckAt;
static uint16_t   heatCheckTemp;
static uint32_t   tempAvgX16;

static bool       leftHand; // applied, not merely selected in the menu

static TickType_t now() { return xTaskGetTickCount(); }
static uint8_t    brightnessDuty() { return get(DisplayBrightness) >= 10 ? 105 : get(DisplayBrightness) * 10; }
static bool       heating(Mode m) { return m == Mode::Work || m == Mode::Boost || m == Mode::Sleep || m == Mode::Calib; }
static bool       usesPower(Mode m) { return heating(m) || m == Mode::Adapt || m == Mode::TipTest; }
static bool       isFault(Mode m) { return m >= Mode::NoTip; }

static void applyHand() {
  leftHand = get(OrientationMode) & 1;
  LCD::setRotation(leftHand, false);
}

static void beep(uint8_t n) {
  if (get(EmberVolume)) {
    beeps     = n * 2 - 1;
    beepUntil = now() + TICKS_100MS;
    setBuzzer(true);
  }
}

static void go(Mode m) {
  const bool was = heating(s.mode), is = heating(m);
  if (s.mode == Mode::Calib && m != Mode::Calib && !calOk) {
    for (uint8_t i = 0; i < 3; i++) {
      set(calOpt(i), calBackup[i]);
    }
  }
  if (is && !was) {
    hs02LogWrite(LogHeating, get(PowerLimit));
  }
  if (was && !is) {
    currentTempTargetDegC = 0;
    hs02LogWrite(LogIdle, 0);
    saveSettings(); // keeps a target changed while soldering
  }
  if (s.mode == Mode::Adapt && m != Mode::Adapt) {
    hs02LogWrite(LogIdle, 0);
  }
  if (isFault(m) && !isFault(s.mode)) {
    beep(3);
  }
  if (m == Mode::Work && s.mode != Mode::Boost) {
    ready         = false;
    heatCheckAt   = now() + 8 * TICKS_SECOND;
    heatCheckTemp = s.cur;
  }
  forceX10Watts  = 0;
  hs02RawDuty    = 0;
  rawTemperature = m == Mode::Calib;
  if (!isMain(m)) {
    s.service = false;
  }
  s.mode         = m;
  modeSince      = now();
}
static void menuRoot() {
  s.cat = -1;
  s.sel = 0;
  go(Mode::Menu);
}

static void openItem(Item k) {
  s.key = k;
  switch (k) {
  case CALIB:
    for (uint8_t i = 0; i < 3; i++) {
      calBackup[i] = get(calOpt(i));
    }
    calOk  = false;
    s.cal  = 0;
    s.meas = 150;
    return go(Mode::Calib);
  case ADAPT:
    return go(Mode::AdaptAsk);
  case RESET:
    s.yes = false;
    return go(Mode::Reset);
  case ABOUT:
    return go(Mode::About);
  case STATS:
    return go(Mode::Stats);
  case TIPTEST:
    return go(Mode::TipAsk);
  case SERVICE:
    go(Mode::Standby);
    s.service = true;
    return;
  default:
    backup[0] = get(range(k).opt);
    backup[1] = get(SolderingTemp);
    return go(Mode::Edit);
  }
}

// Applied live while editing, so the effect is visible before saving
static void applyLive(Item k) {
  if (k == BRIGHT) {
    LCD::setBrightness(brightnessDuty());
  } else if (k == VOL) {
    hs02SetBuzzerVolume(get(EmberVolume));
    beep(1);
  }
}

static void nudge(int8_t dir) {
  switch (s.mode) {
  case Mode::Standby:
  case Mode::Work:
    set(SolderingTemp, clamp((int32_t)get(SolderingTemp) + dir * get(TempChangeShortStep), 100, 450));
    break;
  case Mode::Menu: {
    const uint8_t n = s.cat < 0 ? 4 : CAT_LEN[s.cat];
    s.sel           = (s.sel + n + dir) % n; // right arrow goes down the list
    break;
  }
  case Mode::Calib: {
    const uint16_t nominal = 150 + s.cal * 100;
    s.meas                 = clamp(s.meas + dir, nominal - 80, nominal + 80);
    break;
  }
  case Mode::Reset:
    s.yes = dir > 0;
    break;
  case Mode::TipResult:
    if (dir > 0 && s.tipMilliohm) {
      set(refOpt(), s.tipMilliohm);
      saveSettings();
      s.refSaved = true;
    }
    break;
  case Mode::Edit: {
    const Range    r   = range(s.key);
    const uint16_t old = get(r.opt);
    int8_t         d   = dir;
    if (s.key == HAND) {
      d = -dir; // "Left" is drawn on the left
    }
    set(r.opt, stepped(old, d, r));
    if (s.key <= P2 && s.key == get(EmberPresetActive) && get(SolderingTemp) == old) {
      set(SolderingTemp, get(r.opt));
    }
    if (get(r.opt) != old) {
      applyLive(s.key);
    }
    break;
  }
  default:
    break;
  }
}

// ---- tip resistance ----------------------------------------------------------------------
// The heater gets pulses of two sizes. The growth of current per volt between them gives the
// resistance, so neither the zero error of the amplifier nor a slow transistor matters. Each
// size is five neighbouring PWM values wide, which evens out where the samples fall in the PWM.
static uint32_t testI[10], testV[10];
static uint8_t  testN[10], testBase[2], testStep;

static void startTipTest() {
  const uint32_t full  = (uint32_t)s.voltsX10 * s.voltsX10 / 25; // x10 W with a 2.5 ohm tip
  const uint32_t limit = get(PowerLimit) < 45 ? get(PowerLimit) : 45;
  const uint32_t high  = limit * 10 * 128 / (full ? full : 1);
  testBase[1]          = high > 110 ? 110 : high < 24 ? 24 : high;
  testBase[0]          = testBase[1] / 3;
  memset(testI, 0, sizeof(testI));
  memset(testV, 0, sizeof(testV));
  memset(testN, 0, sizeof(testN));
  testStep      = 0;
  s.tipMilliohm = 0;
  s.refSaved    = false;
  go(Mode::TipTest);
}

static void tipTest() {
  if (measured) {
    bool full = true;
    for (uint8_t k = 0; k < 10; k++) {
      if (load.duty == testBase[k / 5] + k % 5 && testN[k] < 200) {
        testI[k] += load.i;
        testV[k] += load.v;
        testN[k]++;
      }
      full = full && testN[k] >= 2;
    }
    if (full) {
      float g[2] = {0, 0};
      for (uint8_t k = 0; k < 10; k++) {
        g[k / 5] += (float)testI[k] / (float)testV[k] / 5;
      }
      const float slope = (g[1] - g[0]) * 128 / (testBase[1] - testBase[0]); // counts of current per count of voltage
      const float mohm  = slope > 0 ? 4.8f / get(VoltageDiv) / (LOAD_UA_COUNT * 1e-6f) / slope * 1000 : 0;
      s.tipMilliohm     = mohm > 300 && mohm < 15000 ? (uint16_t)(mohm + 0.5f) : 0;
      return go(Mode::TipResult);
    }
    testStep++;
  }
  if (testStep > 60 || now() - modeSince > 5 * TICKS_SECOND || s.cur > 300) {
    return go(Mode::TipResult);
  }
  const uint8_t k = testStep % 10; // small and large pulses take turns
  hs02RawDuty     = testBase[k & 1] + k / 2;
  forceX10Watts   = 100; // the real size is set by hs02RawDuty
}

static void okShort() {
  switch (s.mode) {
  case Mode::Standby:
    return go(Mode::Work);
  case Mode::Work: {
    const uint8_t next = (get(EmberPresetActive) + 1) % 3;
    set(EmberPresetActive, next);
    set(SolderingTemp, get((SettingsOptions)(EmberPreset1 + next)));
    ready = false;
    return;
  }
  case Mode::Menu:
    if (s.cat < 0) {
      s.cat = s.sel;
      s.sel = 0;
      return;
    }
    return openItem(CATS[s.cat][s.sel]);
  case Mode::Edit:
    saveSettings();
    if (s.key == VOLT) {
      hs02SetPDVoltage(get(EmberPDVoltage));
    } else if (s.key == HAND) {
      applyHand();
    }
    if (s.fresh) {
      s.fresh = false;
      return go(Mode::Standby);
    }
    return go(Mode::Menu);
  case Mode::Calib:
    set(calOpt(s.cal), s.meas);
    if (s.cal < 2) {
      s.cal++;
      s.meas = 150 + s.cal * 100;
      return;
    }
    calOk = true;
    return go(Mode::CalDone);
  case Mode::AdaptAsk:
    s.adaptW = 10;
    return go(Mode::Adapt);
  case Mode::Reset:
    if (!s.yes) {
      return go(Mode::Menu);
    }
    resetSettings();
    hs02SetPDVoltage(get(EmberPDVoltage));
    hs02SetBuzzerVolume(get(EmberVolume));
    applyHand();
    LCD::setBrightness(brightnessDuty());
    s.fresh = true;
    s.cat   = -1;
    s.sel   = 0;
    return openItem(LANG);
  case Mode::Overload:
    s.cat = 1;
    s.sel = 1;
    return openItem(LIMIT);
  case Mode::CalDone:
  case Mode::Adapted:
  case Mode::About:
  case Mode::Stats:
  case Mode::TipResult:
    return go(Mode::Menu);
  case Mode::TipAsk:
    if (s.cur <= TEST_MAX_C) {
      startTipTest();
    }
    return;
  case Mode::HotHandle:
    if (s.handle < HANDLE_OK_C) {
      go(Mode::Standby);
    }
    return;
  case Mode::HighV:
    if (s.voltsX10 < 225) {
      go(Mode::Standby);
    }
    return;
  case Mode::Short:
    if (tipWasOut) { // a shorted tip must be pulled out first
      hs02ClearShort();
      return go(Mode::Standby);
    }
    return;
  case Mode::LowV:
  case Mode::NoHeat:
  case Mode::Dropped:
    return go(Mode::Standby);
  default:
    return;
  }
}

static void okLong() {
  switch (s.mode) {
  case Mode::Work:
    return go(Mode::Standby);
  case Mode::Standby:
    if (s.service) { // back to where it was opened from
      return go(Mode::Menu);
    }
    return menuRoot();
  case Mode::Sleep:
  case Mode::NoTip:
  case Mode::LowV:
    return menuRoot();
  case Mode::Menu:
    if (s.cat < 0) {
      return go(Mode::Standby);
    }
    s.sel = s.cat;
    s.cat = -1;
    return;
  case Mode::Edit:
    if (s.fresh) {
      return;
    }
    set(range(s.key).opt, backup[0]);
    set(SolderingTemp, backup[1]);
    applyLive(s.key);
    return go(Mode::Menu);
  case Mode::Calib:
  case Mode::CalDone:
  case Mode::AdaptAsk:
  case Mode::Adapt:
  case Mode::Adapted:
  case Mode::Reset:
  case Mode::About:
  case Mode::Stats:
  case Mode::TipAsk:
  case Mode::TipTest:
  case Mode::TipResult:
    return go(Mode::Menu);
  default:
    return;
  }
}

static uint8_t readKeys() {
  // Turning the iron over for the other hand turns the buttons over with it
  const bool left = leftHand;
  const bool a = getButtonA(), b = getButtonB();
  // On a 02A_V0.1 board A is the left arrow and B the right one: left is minus, right is plus
  return ((left ? b : a) ? Minus : 0) | (getButtonOK() ? Ok : 0) | ((left ? a : b) ? Plus : 0);
}

static void buttons() {
  static uint8_t    keys = 0xFF; // 0xFF: wait until everything is released after power-on
  static uint8_t    seen;        // all keys touched during this press
  static bool       wasLong;
  static TickType_t since;
  const uint8_t     k = readKeys();
  if (k) {
    lastButtonTime = now();
  }
  if (keys == 0xFF) {
    if (k == 0) {
      keys = 0;
    }
    return;
  }
  if (k != keys) {
    if (k & ~keys) { // another key went down
      if (keys == 0) {
        seen    = 0;
        wasLong = false;
      }
      seen |= k;
      since = now();
    }
    keys = k;
    if (s.mode == Mode::Boost && !(k & Plus)) {
      go(Mode::Work);
    }
    if (k == 0 && !wasLong) {
      if (s.mode == Mode::Sleep) {
        go(Mode::Work);
      } else if (seen == Ok) {
        okShort();
      } else if (seen == Minus || seen == Plus) {
        nudge(seen == Plus ? 1 : -1);
      }
    }
    return;
  }
  if (!k || now() - since < 450) {
    return;
  }
  if (!wasLong) {
    wasLong = true;
    if (k == Ok && seen == Ok) {
      okLong();
    } else if (k == (Minus | Plus)) {
      if (s.mode == Mode::Work || s.mode == Mode::Standby) {
        menuRoot();
      } else if (s.mode == Mode::Menu) {
        go(Mode::Standby);
      }
    } else if (s.mode == Mode::Work && seen == Plus && get(BoostTemp)) {
      go(Mode::Boost);
    } else if (s.mode == Mode::Work && seen == Minus) {
      sleepArmed = false; // the hand is still moving: wait for the iron to be put down
      go(Mode::Sleep);
    }
    return;
  }
  if ((k == Minus || k == Plus) && seen == k && (s.mode == Mode::Standby || s.mode == Mode::Edit || s.mode == Mode::Calib)) {
    if (!(s.mode == Mode::Edit && isChoice(s.key))) {
      static bool skip;
      skip = !skip;
      if (!skip) {
        nudge(k == Plus ? 1 : -1); // every other frame, about 12 steps a second
      }
    }
  }
}

static bool hasMotion() { return DetectedAccelerometerVersion != AccelType::None && DetectedAccelerometerVersion != AccelType::Scanning; }

static uint32_t idleTime() {
  const uint32_t b = now() - lastButtonTime, m = now() - lastMovementTime;
  return hasMotion() && lastMovementTime && m < b ? m : b;
}

static void sense() {
  const uint16_t t   = clamp(TipThermoModel::getTipInC(), 0, 999);
  const bool     out = isTipDisconnected();
  if (out) {
    // nothing to measure, keep the last value
  } else if (tempAvgX16 == 0 || t > tempAvgX16 / 16 + 30 || t + 30 < tempAvgX16 / 16) {
    tempAvgX16 = t * 16; // follow big changes at once, smooth the small ones
  } else {
    tempAvgX16 += t - (tempAvgX16 + 8) / 16;
  }
  s.cur      = (tempAvgX16 + 8) / 16;
  s.watts    = (x10WattHistory.average() + 5) / 10;
  s.voltsX10 = getInputVoltageX10(get(VoltageDiv), 0);

  s.handle   = getHandleTemperature(0) / 10;

  static uint16_t lastSeq;
  static uint32_t zero; // current reading with the heater off
  Hs02Load        fresh;
  measured = hs02GetLoad(fresh) && fresh.seq != lastSeq;
  if (measured) {
    load              = fresh;
    lastSeq           = load.seq;
    const uint32_t mA = loadMilliamps(load.i);
    if (load.duty == 0) {
      stuckFrames = mA > STUCK_MA ? (stuckFrames < 200 ? stuckFrames + 1 : 200) : 0;
      if (mA < 500) {
        zero = mA;
      }
    } else {
      stuckFrames = 0;
    }
    const uint32_t real = mA > zero ? (mA - zero) / 10 : 0;
    s.ampsX100          = (s.ampsX100 * 3 + real + 2) / 4;
  }
  highVFrames = s.voltsX10 > 230 ? (highVFrames < 200 ? highVFrames + 1 : 200) : 0;
  hotFrames   = s.handle >= HANDLE_MAX_C ? (hotFrames < 200 ? hotFrames + 1 : 200) : 0;

  noTipFrames    = out ? (noTipFrames < 200 ? noTipFrames + 1 : 200) : 0;
  if (out) {
    tipWasOut                   = true;
    heaterThermalRunawayCounter = 0; // an open input is not a runaway
  }
  overFrames              = (!out && t > 490) ? (overFrames < 200 ? overFrames + 1 : 200) : 0;
  const uint16_t minVolts = get(EmberPDVoltage) == 0 ? 75 : 90;
  lowVFrames              = (now() > 2 * TICKS_SECOND && s.voltsX10 < minVolts) ? (lowVFrames < 200 ? lowVFrames + 1 : 200) : 0;
}

// The same fault without the current sensor: the heater has been off for a while and the tip
// still climbs by 60 degrees within two seconds and stays there
static bool heatsByItself() {
  static TickType_t offSince, refAt;
  static uint16_t   ref;
  static uint8_t    frames;
  if (usesPower(s.mode) || s.mode == Mode::Boot || noTipFrames) {
    offSince = refAt = now();
    ref              = s.cur;
    frames           = 0;
    return false;
  }
  if (now() - offSince < 3 * TICKS_SECOND) {
    refAt = now();
    ref   = s.cur;
    return false;
  }
  if (s.cur > 120 && s.cur > ref + 60) {
    return ++frames >= 25;
  }
  frames = 0;
  if (s.cur < ref || now() - refAt > 2 * TICKS_SECOND) {
    refAt = now();
    ref   = s.cur;
  }
  return false;
}

static void protect() {
  const bool climbing = heatsByItself();
  if (s.mode == Mode::Stuck) {
    return;
  }
  if (stuckFrames >= 6 || climbing) {
    go(Mode::Stuck);
    hs02SetPDVoltage(0);     // 9 V heats five times weaker than 20 V
    hs02SetBuzzerVolume(10); // this one is heard even with the sound off
    return;
  }
  if (s.mode == Mode::Boot) {
    return;
  }
  const bool settings = s.mode >= Mode::Menu && s.mode < Mode::NoTip && s.mode != Mode::Calib && s.mode != Mode::Adapt && s.mode != Mode::TipTest;
  if (hs02ShortLatched() && s.mode != Mode::Short) {
    tipWasOut = false;
    return go(Mode::Short);
  }
  if (s.mode == Mode::Short || s.mode == Mode::Over) {
    return;
  }
  if (hs02Dropped) {
    hs02Dropped = false;
    // Also shown when idle, so it can be tried with a cold tip
    if (usesPower(s.mode) || s.mode == Mode::Standby) {
      return go(Mode::Dropped);
    }
  }
  if (overFrames >= 30) { // pulling a tip out sweeps through these values for up to half a second
    return go(Mode::Over);
  }
  if (highVFrames >= 3 && s.mode != Mode::HighV) {
    return go(Mode::HighV);
  }
  if (hotFrames >= 25 && usesPower(s.mode)) {
    return go(Mode::HotHandle);
  }
  if (settings || s.mode == Mode::Overload || s.mode == Mode::HighV) {
    return;
  }
  if (lowVFrames >= 5 && s.mode != Mode::LowV) {
    return go(Mode::LowV);
  }
  if (noTipFrames >= 5 && s.mode != Mode::NoTip && s.mode != Mode::LowV) {
    return go(Mode::NoTip);
  }
  if (s.mode == Mode::NoTip && noTipFrames == 0) {
    return go(Mode::Standby);
  }
  if (heaterThermalRunawayCounter > 8) {
    heaterThermalRunawayCounter = 0;
    return go(Mode::NoHeat);
  }
  // Full power for eight seconds and still nearly cold: the sensor or the heater is not working
  if ((s.mode == Mode::Work || s.mode == Mode::Boost) && (int32_t)(now() - heatCheckAt) >= 0) {
    if (s.cur < 120 && s.watts >= 10 && s.cur < heatCheckTemp + 10) {
      return go(Mode::NoHeat);
    }
    heatCheckAt   = now() + 8 * TICKS_SECOND;
    heatCheckTemp = s.cur;
  }
}

static void chargerTest() {
  // Short pulses of growing power: the charger sees the load, the tip stays moderately warm
  static TickType_t pulseAt;
  static bool       on;
  if (now() - modeSince < TICKS_100MS) {
    pulseAt = now();
    on      = false;
  }
  if (on) {
    if (now() - pulseAt >= TICKS_100MS) {
      forceX10Watts = 0;
      on            = false;
      pulseAt       = now();
      if (s.adaptW >= 100) {
        set(PowerLimit, 100);
        saveSettings();
        return go(Mode::Adapted);
      }
      s.adaptW++;
    }
  } else if (now() - pulseAt >= 4 * TICKS_100MS && s.cur < 350) {
    hs02LogWrite(LogAdapt, s.adaptW);
    forceX10Watts = s.adaptW * 10;
    on            = true;
    pulseAt       = now();
  }
}

static void run() {
  switch (s.mode) {
  case Mode::Boot:
    if (now() - modeSince > 3 * TICKS_SECOND / 2) {
      const uint32_t last = hs02LogLast();
      const uint8_t  type = last >> 8, value = last & 0xFF;
      if (type != LogIdle && type != 0) {
        hs02LogWrite(LogIdle, 0);
      }
      if (s.fresh) {
        openItem(LANG);
      } else if (type == LogAdapt) { // the charger tripped during the test
        set(PowerLimit, value > 13 ? value - 3 : 10);
        saveSettings();
        s.cat = 1;
        s.sel = 2;
        go(Mode::Adapted);
      } else if (type == LogHeating && !isTipDisconnected() && s.cur > 120 && s.cur * 10 > get(SolderingTemp) * 7) {
        go(Mode::Overload); // power vanished a few seconds ago, in the middle of heating
      } else {
        go(Mode::Standby);
      }
    }
    break;
  case Mode::Work:
    currentTempTargetDegC = get(SolderingTemp);
    if (!ready && s.cur + 4 >= get(SolderingTemp) && s.cur <= get(SolderingTemp) + 10) {
      ready = true;
      beep(1);
    }
    if (get(EmberSleepMin) && idleTime() > (uint32_t)get(EmberSleepMin) * TICKS_MIN) {
      sleepArmed = true;
      go(Mode::Sleep);
    }
    break;
  case Mode::Boost:
    currentTempTargetDegC = get(BoostTemp);
    if (get(EmberBoostSec) && now() - modeSince > (uint32_t)get(EmberBoostSec) * TICKS_SECOND) {
      go(Mode::Work); // the next boost needs the button to be released first
      beep(2);
    }
    break;
  case Mode::Sleep: {
    const uint16_t t      = get(SleepTemp);
    currentTempTargetDegC = t < get(SolderingTemp) ? t : get(SolderingTemp);
    const bool moving     = hasMotion() && lastMovementTime && now() - lastMovementTime < TICKS_100MS * 3;
    if (moving) {
      if (sleepArmed) {
        go(Mode::Work);
        break;
      }
      stillSince = now();
    } else if (!sleepArmed && now() - stillSince > 2 * TICKS_SECOND && now() - modeSince > 2 * TICKS_SECOND) {
      sleepArmed = true;
    }
    if (get(EmberOffMin) && now() - modeSince > (uint32_t)get(EmberOffMin) * TICKS_MIN) {
      go(Mode::Standby);
    }
    break;
  }
  case Mode::Calib:
    currentTempTargetDegC = 150 + s.cal * 100;
    if (idleTime() > 10 * (uint32_t)TICKS_MIN) {
      go(Mode::Menu);
    }
    break;
  case Mode::Adapt:
    chargerTest();
    break;
  case Mode::TipTest:
    tipTest();
    break;
  case Mode::Stuck:
    if (!beeps) {
      beeps     = 9;
      beepUntil = now() + TICKS_100MS;
      setBuzzer(true);
    }
    break;
  case Mode::Menu:
  case Mode::Edit:
  case Mode::About:
  case Mode::Stats:
  case Mode::Reset:
  case Mode::AdaptAsk:
  case Mode::TipAsk:
  case Mode::TipResult:
    if (now() - lastButtonTime > TICKS_MIN && !s.fresh) {
      if (s.mode == Mode::Edit) {
        okLong(); // not confirmed: put the old value back
      }
      go(Mode::Standby);
    }
    break;
  default:
    break;
  }
  if (!heating(s.mode)) {
    currentTempTargetDegC = 0;
  }
}

static void sounds() {
  if (beeps && (int32_t)(now() - beepUntil) >= 0) {
    beeps--;
    setBuzzer(beeps & 1);
    beepUntil = now() + TICKS_100MS;
  }
  if (!beeps) {
    setBuzzer(false);
  }
}

static void leds() {
  if (s.mode == Mode::Work || s.mode == Mode::Boost) {
    setStatusLED(ready ? LED_HOT : LED_HEATING);
  } else {
    setStatusLED(s.cur > 55 ? LED_COOLING_STILL_HOT : LED_STANDBY);
  }
}

bool heaterAllowed() { return now() - lastFrame < 2 * TICKS_SECOND && !hs02ShortLatched(); }

// Points: what the iron believed (150, 250, 350) against what the thermometer showed.
int32_t correctTempCx10(int32_t t) {
  if (rawTemperature) {
    return t;
  }
  int32_t x0 = 250, y0 = 250;
  for (uint8_t i = 0; i < 3; i++) {
    const int32_t x1 = 1500 + i * 1000;
    int32_t       y1 = (int32_t)get(calOpt(i)) * 10;
    if (y1 < y0 + 200) {
      y1 = y0 + 200; // never let a bad point turn the curve over
    }
    if (t <= x1 || i == 2) {
      return y0 + (t - x0) * (y1 - y0) / (x1 - x0);
    }
    x0 = x1;
    y0 = y1;
  }
  return t;
}

// Weak chargers and power banks: when the voltage under load falls 12 % below the idle one the
// limit drops by 15 % a cycle, and it creeps back by 4 W a second once the voltage recovers.
int32_t sagLimit(int32_t limitX10) {
  static uint16_t seq;
  static uint32_t idle;
  static int32_t  cur; // 0: not limiting
  Hs02Load        l;
  if (hs02GetLoad(l) && l.seq != seq) {
    seq              = l.seq;
    const uint32_t v = loadVoltsX10(l.v, get(VoltageDiv));
    if (l.duty == 0) {
      idle = v;
    } else if (idle && v * 100 < idle * 88) {
      cur = (cur ? cur : limitX10) * 85 / 100;
      cur = cur < 100 ? 100 : cur;
    } else if (cur && v * 100 > idle * 93) {
      cur += 2;
    }
  }
  if (!get(EmberSag) || cur >= limitX10) {
    cur = 0;
  }
  sagging = cur != 0;
  return cur ? cur : limitX10;
}

// Graph points, soldering time and energy
static void track() {
  static TickType_t last, pointAt, savedAt;
  static uint32_t   part, second; // x10 W * ms not yet counted as 0.01 Wh; ms not yet counted as a second
  const uint32_t    dt = now() - last < TICKS_SECOND ? now() - last : 0;
  last                 = now();
  if (now() - pointAt >= TICKS_SECOND / 5) {
    pointAt       = now();
    histT[histAt] = noTipFrames ? 0 : s.cur ? s.cur : 1;
    histW[histAt] = s.watts > 100 ? 100 : s.watts;
    histAt        = (histAt + 1) % HIST;
  }
  if (!heating(s.mode)) {
    savedAt = now();
    return;
  }
  part += x10WattHistory.average() * dt;
  while (part >= 360000) {
    part -= 360000;
    sessionCWh++;
    const uint16_t c = get(EmberTotCWh) + 1;
    set(EmberTotCWh, c % 100);
    set(EmberTotWh, get(EmberTotWh) + c / 100);
  }
  if (s.mode == Mode::Work || s.mode == Mode::Boost) {
    sessionMs += dt;
    second += dt;
    if (second >= 1000) {
      second -= 1000;
      const uint16_t t = get(EmberTotSec) + 1;
      set(EmberTotSec, t % 3600);
      set(EmberTotHours, get(EmberTotHours) + t / 3600);
    }
  }
  if (now() - savedAt > 10 * (uint32_t)TICKS_MIN) { // the iron is usually just unplugged
    savedAt = now();
    saveSettings();
  }
}

static void flush() {
  static uint32_t last;
  uint32_t        h = 2166136261u;
  for (uint16_t i = 0; i < sizeof(fb); i += 4) {
    h = (h ^ *(const uint32_t *)(const void *)(fb + i)) * 16777619u;
  }
  if (h != last) {
    last = h;
    LCD::flush4bpp(fb, palette);
  }
}

void start() {
  s.fresh = settingsWereReset;
  LCD::setBrightness(0);
  LCD::initialize();
  applyHand();
  hs02SetBuzzerVolume(get(EmberVolume));
  draw();
  flush();
  LCD::setBrightness(brightnessDuty());
  modeSince = lastButtonTime = lastFrame = now();
}

void frame() {
  lastFrame = now();
  sense();
  buttons();
  protect();
  run();
  track();
  sounds();
  leds();
  draw();
  flush();
}
} // namespace Ember

void startGUITask(void const *argument) {
  (void)argument;
  Ember::start();
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    Ember::frame();
    vTaskDelayUntil(&wake, TICKS_100MS * 4 / 10);
  }
}
#endif // EMBER_UI
