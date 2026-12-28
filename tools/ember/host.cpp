// Runs the real EmberUI.cpp on a computer: scripted buttons, a simple thermal model, faults.
//   tools/ember/run.sh  ->  tools/ember/out/*.ppm and a pass/fail list
#include "BSP.h"
#include "Buttons.hpp"
#include "DropDetector.hpp"
#include <cmath>
#undef INFINITY // Settings.h has an item with this name
#include <functional>
#include "EmberUI.hpp"
#include "LCD.hpp"
#include "LoadMeter.hpp"
#include "Settings.h"
#include "TipThermoModel.h"
#include "main.hpp"
#include "power.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace Ember;
using M = Mode;

namespace Ember { int missingGlyphs = 0; }
static TickType_t  tick = 0;
static double      tip = 25, power = 0;
static bool        out = false, shorted = false, dead = false, buzz = false;
static int         vX10 = 200, keysDown = 0, brightness = 0, pdIndex = -1, vol = -1, beepsHeard = 0, saves = 0;
static bool        rot = false;
static uint32_t    logWord = 0;
static uint8_t     flash[512];
static std::string dir;
TickType_t         xTaskGetTickCount() { return tick; }
TickType_t         lastButtonTime = 0;
volatile TickType_t lastMovementTime = 0;
volatile AccelType DetectedAccelerometerVersion = AccelType::KXTJ3;
bool               settingsWereReset = false;
uint8_t            hs02UnknownI2C    = 0;
volatile bool      hs02Dropped       = false;
volatile int16_t   hs02Accel[3]      = {82, -900, 3990};
volatile uint8_t   hs02RawDuty       = 0;
static int         handleT = 43;
uint16_t           getHandleTemperature(uint8_t) { return handleT * 10; }
volatile TemperatureType_t currentTempTargetDegC = 0;
uint8_t            heaterThermalRunawayCounter = 0;
expMovingAverage<uint32_t, wattHistoryFilter> x10WattHistory;
uint8_t            getButtonA() { return keysDown & 1; }        // physical left
uint8_t            getButtonB() { return (keysDown >> 2) & 1; } // physical right
uint8_t            getButtonOK() { return (keysDown >> 1) & 1; }
void               setBuzzer(bool on) { if (on && !buzz) beepsHeard++; buzz = on; }
void               setStatusLED(const enum StatusLED) {}
void               resetWatchdog() {}
uint16_t           getInputVoltageX10(uint16_t, uint8_t) { return vX10; }
bool               isTipDisconnected() { return out; }
TemperatureType_t  TipThermoModel::getTipInC(bool) { return out ? 1900 : (int)tip; }
void               hs02SetPDVoltage(uint8_t i) { pdIndex = i; }
void               hs02SetBuzzerVolume(uint8_t v) { vol = v; }
bool               hs02ShortLatched() { return shorted; }
void               hs02ClearShort() { shorted = false; }
void               hs02LogWrite(uint8_t t, uint8_t v) { logWord = t << 8 | v; }
uint32_t           hs02LogLast() { return logWord; }
extern const bool HasFahrenheit;
const bool HasFahrenheit = true;
bool               isLastLanguageOption() { return true; }
void               flash_read_buffer(uint8_t *b, const uint16_t n) { memcpy(b, flash, n); }
void               flash_save_buffer(const uint8_t *b, const uint16_t n) { memcpy(flash, b, n); saves++; }
void               LCD::initialize() {}
void               LCD::setRotation(bool l, bool) { rot = l; }
void               LCD::setBrightness(uint8_t b) { brightness = b; }
static uint16_t    pal[16];
static uint8_t     seenFb[6400];
void               LCD::flush4bpp(const uint8_t *f, const uint16_t *p) { memcpy(seenFb, f, 6400); memcpy(pal, p, 32); }

// Heater, transistor, shunt amplifier and the ADC taking a sample every 126 us of a 20 kHz PWM
static double   ohm = 2.5, lateOff = 0, ampZero = 0, supplyR = 0, gridPhase = 0;
static bool     mosfetDead = false, noMeter = false;
static Hs02Load meter = {0, 0, 0, 0};
bool            hs02GetLoad(Hs02Load &o) { o = meter; return !noMeter && meter.v != 0; }
static void measure() { // one 50 ms cycle
  const double full = vX10 / 10.0 * vX10 / 10.0 / ohm;
  int          duty = power > 0 ? (int)(power / full * 127) : 0;
  duty              = duty > 127 ? 127 : duty;
  if (forceX10Watts && hs02RawDuty) duty = hs02RawDuty;
  if (!heaterAllowed()) duty = 0;
  const double on = out ? 0 : mosfetDead ? 1 : duty ? duty / 128.0 + lateOff : 0;
  const double v  = vX10 / 10.0 - on * vX10 / 10.0 / ohm * supplyR;
  double       si = 0, sv = 0;
  for (int k = 0; k < 200; k++) {
    const double phase = fmod(gridPhase + k * 126.0 / 50.0, 1.0);
    si += (int)((phase < on ? v / ohm / 0.00336 : 0) + ampZero);
    sv += (int)(v * 10 * 540 / 48);
  }
  meter.i = si; meter.v = sv; meter.duty = duty; meter.seq++;
}

static void step(int n = 1) {
  while (n--) {
    tick += 40;
    frame();
    const double target = heaterAllowed() ? (double)currentTempTargetDegC : 0;
    const double limit  = getSettingValue(PowerLimit);
    power = forceX10Watts ? forceX10Watts / 10.0 : target > 0 ? (target - tip) * 4 : 0;
    power = power < 0 ? 0 : power > limit && !forceX10Watts ? limit : power;
    if (out || shorted) power = 0;
    static int since = 0;
    if ((since += 40) >= 50) { since -= 50; measure(); }
    x10WattHistory.update((uint32_t)(power * 10));
    if (!dead) tip += (power * 2.2 - (tip - 25) * 0.09) * 0.04;
  }
}
static void secs(double s) { step((int)(s * 25)); }
static void tap(int k) { keysDown = k; step(3); keysDown = 0; step(2); }
static void hold(int k, double s = 0.6) { keysDown = k; secs(s); keysDown = 0; step(2); }
enum { MI = 1, OK = 2, PL = 4 };
static int fails = 0;
#define CHECK(c) do { const bool r = (c); printf("%s %s\n", r ? "ok  " : "FAIL", #c); fails += !r; } while (0)

static void shot(const char *name) {
  draw();
  FILE *f = fopen((dir + "/" + name + ".ppm").c_str(), "wb");
  fprintf(f, "P6\n160 80\n255\n");
  for (int y = 0; y < 80; y++)
    for (int x = 0; x < 160; x++) {
      const uint8_t  b = fb[y * 80 + x / 2];
      const uint16_t v = palette[(x & 1) ? b >> 4 : b & 15];
      const uint8_t  p[3] = {(uint8_t)((v >> 11) * 255 / 31), (uint8_t)(((v >> 5) & 63) * 255 / 63), (uint8_t)((v & 31) * 255 / 31)};
      fwrite(p, 1, 3, f);
    }
  fclose(f);
}
static void boot() { tick += 100000; s = State(); lastMovementTime = 0; start(); secs(2); }
static uint16_t S(SettingsOptions o) { return getSettingValue(o); }

static void gallery() {
  const State keep = s;
  auto put = [&](const char *n, M m, int cat = -1, int sel = 0, Item k = P0) { s = State(); s.mode = m; s.cat = cat; s.sel = sel; s.key = k; s.cur = 330; s.watts = 11; shot(n); };
  const std::string L = S(EmberLanguage) ? "en_" : "uk_";
  auto n = [&](const char *x) { static std::string t; t = L + x; return t.c_str(); };
  put(n("01_boot"), M::Boot);
  s = State(); s.mode = M::Standby; shot(n("02_standby"));
  s.mode = M::Work; s.cur = 212; s.watts = 65; shot(n("03_heating"));
  s.cur = 300; s.watts = 11; shot(n("04_soldering"));
  s.mode = M::Boost; s.cur = 394; s.watts = 65; shot(n("05_boost"));
  s.mode = M::Sleep; s.cur = 150; shot(n("06_sleep"));
  for (int i = 0; i < 4; i++) put(n(("07_menu" + std::to_string(i)).c_str()), M::Menu, -1, i);
  const int len[4] = {9, 4, 4, 10};
  for (int c = 0; c < 4; c++) for (int i = 0; i < len[c]; i++) put(n(("08_cat" + std::to_string(c) + std::to_string(i)).c_str()), M::Menu, c, i);
  for (int k = 0; k <= VIEW; k++) if (k != CALIB && k != ADAPT && k != RESET && k != ABOUT && k != TIPTEST) put(n(("09_edit" + std::string(k < 10 ? "0" : "") + std::to_string(k)).c_str()), M::Edit, 0, 0, (Item)k);
  setSettingValue(EmberOffMin, 0); put(n("09_editoff"), M::Edit, 0, 0, OFFMIN); setSettingValue(EmberOffMin, 30);
  setSettingValue(PowerLimit, 100); put(n("09_edit100"), M::Edit, 0, 0, LIMIT); setSettingValue(PowerLimit, 65);
  const std::pair<const char *, M> rest[] = {{"10_calib", M::Calib}, {"11_caldone", M::CalDone}, {"12_adaptask", M::AdaptAsk}, {"13_adapt", M::Adapt}, {"14_adapted", M::Adapted}, {"15_reset", M::Reset}, {"16_about", M::About},
    {"17_notip", M::NoTip}, {"18_lowv", M::LowV}, {"19_short", M::Short}, {"20_over", M::Over}, {"21_noheat", M::NoHeat}, {"22_overload", M::Overload}, {"24_dropped", M::Dropped}, {"25_stuck", M::Stuck}, {"26_hothandle", M::HotHandle}, {"27_highv", M::HighV}, {"28_stats", M::Stats}, {"29_tipask", M::TipAsk}, {"30_tiptest", M::TipTest}};
  for (auto &p : rest) { s = State(); s.mode = p.second; s.cur = 250; s.cal = 1; s.meas = 268; s.adaptW = 47; s.handle = 78; s.voltsX10 = p.second == M::HighV ? 246 : 84; shot(n(p.first)); }
  s = State(); s.mode = M::TipAsk; s.cur = 31; shot(n("29_tipask2"));
  s.mode = M::TipResult; shot(n("31_tipfail")); s.tipMilliohm = 2480; shot(n("31_tipnew")); s.refSaved = true; setSettingValue(EmberRef1, 2480); shot(n("31_tipsaved"));
  s.refSaved = false; s.tipMilliohm = 2560; shot(n("31_tipgood")); s.tipMilliohm = 2690; shot(n("31_tipshift")); s.tipMilliohm = 3120; shot(n("31_tiphigh")); s.tipMilliohm = 2010; shot(n("31_tiplow")); setSettingValue(EmberRef1, 0);
  s = State(); s.service = true; s.cur = 330; s.mode = M::Standby; shot(n("32_service_off")); s.mode = M::Work; s.watts = 31; s.ampsX100 = 157; s.voltsX10 = 198; s.handle = 47; shot(n("32_service_on"));
  setSettingValue(TemperatureInF, 1); s = State(); s.mode = M::Work; s.cur = 450; setSettingValue(SolderingTemp, 450); s.watts = 100; shot(n("23_fahrenheit"));
  setSettingValue(TemperatureInF, 0); setSettingValue(SolderingTemp, 300);
  s = keep;
}

int main(int c, char **v) {
  dir = c > 1 ? v[1] : "out";
  memset(flash, 0xFF, sizeof flash);
  settingsWereReset = loadSettings();
  boot();
  CHECK(settingsWereReset && s.mode == M::Edit && s.key == LANG);
  hold(OK); CHECK(s.mode == M::Edit);
  tap(PL); CHECK(S(EmberLanguage) == 1); tap(MI); tap(OK); CHECK(s.mode == M::Standby && S(EmberLanguage) == 0);
  settingsWereReset = loadSettings(); CHECK(!settingsWereReset);

  // soldering
  CHECK(currentTempTargetDegC == 0);
  beepsHeard = 0; tap(OK); step(); CHECK(s.mode == M::Work && currentTempTargetDegC == 300);
  secs(12); CHECK(tip > 290 && beepsHeard == 1);
  tap(OK); step(); CHECK(currentTempTargetDegC == 330 && S(EmberPresetActive) == 1);
  tap(PL); step(); CHECK(currentTempTargetDegC == 335);
  keysDown = PL; secs(1); CHECK(s.mode == M::Boost && currentTempTargetDegC == 420);
  keysDown = 0; step(2); CHECK(s.mode == M::Work && currentTempTargetDegC == 335);
  hold(MI); step(); CHECK(s.mode == M::Sleep && currentTempTargetDegC == 150);
  lastMovementTime = tick; secs(0.5); CHECK(s.mode == M::Sleep); // hand still moving
  secs(4); lastMovementTime = tick; step(2); CHECK(s.mode == M::Work); // picked up
  keysDown = MI | PL; secs(0.6); keysDown = 0; step(2); CHECK(s.mode == M::Menu && currentTempTargetDegC == 0);
  secs(70); CHECK(s.mode == M::Standby); // idle menu closes
  hold(PL, 2); CHECK(S(SolderingTemp) > 400 && S(SolderingTemp) <= 450);
  tap(OK); hold(OK); CHECK(s.mode == M::Standby && currentTempTargetDegC == 0);
  const uint16_t t0 = S(SolderingTemp); loadSettings(); CHECK(S(SolderingTemp) == t0); // kept over power-off

  // automatic sleep and switch-off
  tap(OK); secs(30 * 60 - 5); CHECK(s.mode == M::Work); secs(10); CHECK(s.mode == M::Sleep);
  secs(30 * 60 + 5); CHECK(s.mode == M::Standby && currentTempTargetDegC == 0);
  setSettingValue(EmberSleepMin, 0); tap(OK); secs(40 * 60); CHECK(s.mode == M::Work); hold(OK); setSettingValue(EmberSleepMin, 30);

  // every menu item: change, cancel, change, save
  const int len[4] = {9, 4, 4, 10};
  for (int cat = 0; cat < 4; cat++) for (int i = 0; i < len[cat]; i++) {
    hold(OK); for (int j = 0; j < cat; j++) tap(PL); tap(OK); for (int j = 0; j < i; j++) tap(PL);
    if (s.cat != cat || s.sel != i) { printf("FAIL navigation %d %d\n", cat, i); fails++; }
    tap(OK);
    if (s.mode == M::Menu) { printf("FAIL opens %d %d\n", cat, i); fails++; }
    if (s.mode == M::Edit) {
      uint8_t before[512]; saveSettings(); memcpy(before, flash, 512);
      tap(MI); tap(MI); tap(PL); tap(MI); hold(OK); saveSettings();
      if (memcmp(before, flash, 512)) { printf("FAIL cancel leaves a change %d %d\n", cat, i); fails++; }
    } else hold(OK);
    if (s.mode != M::Menu) { printf("FAIL back %d %d mode %d\n", cat, i, (int)s.mode); fails++; }
    hold(OK); hold(OK); if (s.mode != M::Standby) { printf("FAIL exit\n"); fails++; }
  }
  auto open = [&](int cat, int i) { const int down = rot ? MI : PL; hold(OK); for (int j = 0; j < cat; j++) tap(down); tap(OK); for (int j = 0; j < i; j++) tap(down); tap(OK); };
  auto leave = [&]() { hold(OK); hold(OK); };
  open(1, 0); tap(MI); tap(MI); CHECK(pdIndex != 1); tap(OK); CHECK(pdIndex == 1 && S(EmberPDVoltage) == 1); leave();
  open(1, 0); tap(PL); tap(PL); tap(PL); tap(OK); CHECK(pdIndex == 3); leave();
  open(3, 1); tap(MI); CHECK(S(OrientationMode) == 1 && !rot); tap(OK); CHECK(rot); leave();
  { const uint16_t a = S(SolderingTemp); tap(MI); CHECK(S(SolderingTemp) > a || a == 450); } // sides swapped with the screen
  open(3, 1); tap(MI); tap(OK); CHECK(!rot && S(OrientationMode) == 0); leave(); // MI is physically on the right now
  open(3, 4); for (int i = 0; i < 12; i++) tap(MI); CHECK(brightness == 10); tap(OK); leave(); setSettingValue(DisplayBrightness, 10);
  open(2, 1); hold(MI, 4); CHECK(S(EmberOffMin) == 0); tap(PL); CHECK(S(EmberOffMin) == 1); hold(OK); leave(); CHECK(S(EmberOffMin) == 30);

  // calibration
  setSettingValue(SolderingTemp, 300); open(0, 7); step(); CHECK(s.mode == M::Calib && currentTempTargetDegC == 150 && rawTemperature);
  for (int i = 0; i < 10; i++) tap(MI); tap(OK); step(); CHECK(currentTempTargetDegC == 250); for (int i = 0; i < 20; i++) tap(PL); tap(OK); for (int i = 0; i < 30; i++) tap(PL); tap(OK);
  CHECK(s.mode == M::CalDone && !rawTemperature && S(EmberCal1) == 140 && S(EmberCal2) == 270 && S(EmberCal3) == 380);
  CHECK(correctTempCx10(1500) == 1400 && correctTempCx10(2500) == 2700 && correctTempCx10(3500) == 3800 && correctTempCx10(3000) == 3250 && correctTempCx10(4000) == 4350 && correctTempCx10(250) == 250);
  tap(OK); leave(); open(0, 7); tap(PL); tap(OK); hold(OK); CHECK(S(EmberCal1) == 140); leave(); // cancelled: old points stay
  for (int i = 0; i < 3; i++) setSettingValue((SettingsOptions)(EmberCal1 + i), 150 + i * 100);
  CHECK(correctTempCx10(4321) == 4321 && correctTempCx10(3) == 3);

  // faults
  tap(OK); secs(5); out = true; secs(0.5); CHECK(s.mode == M::NoTip && currentTempTargetDegC == 0); hold(OK); CHECK(s.mode == M::Menu); hold(OK); step(8); CHECK(s.mode == M::NoTip);
  out = false; step(2); CHECK(s.mode == M::Standby);
  tap(OK); secs(1); shorted = true; step(2); CHECK(s.mode == M::Short && currentTempTargetDegC == 0 && !heaterAllowed());
  tap(OK); CHECK(s.mode == M::Short); out = true; secs(0.5); out = false; step(2); tap(OK); CHECK(s.mode == M::Standby && !shorted);
  tap(OK); vX10 = 80; secs(0.5); CHECK(s.mode == M::LowV && currentTempTargetDegC == 0); tap(OK); secs(0.4); CHECK(s.mode == M::LowV); hold(OK); CHECK(s.mode == M::Menu); hold(OK); vX10 = 200; secs(0.4); if (s.mode == M::LowV) tap(OK); CHECK(s.mode == M::Standby);
  setSettingValue(EmberPDVoltage, 0); vX10 = 86; secs(1); CHECK(s.mode == M::Standby); vX10 = 200; setSettingValue(EmberPDVoltage, 3);
  tip = 25; dead = true; secs(3); tap(OK); secs(10); CHECK(s.mode == M::NoHeat && currentTempTargetDegC == 0); dead = false; tap(OK); CHECK(s.mode == M::Standby);
  tap(OK); dead = true; tip = 600; secs(0.5); CHECK(s.mode == M::Work); secs(1.5); CHECK(s.mode == M::Over); tap(OK); hold(OK); CHECK(s.mode == M::Over && currentTempTargetDegC == 0); dead = false; tip = 25; boot();

  // ---- 0.5 ----
  const auto tapN = [](int k, int n) { while (n--) tap(k); };
  CHECK(s.mode == M::Standby);
  // a transistor that does not switch off
  mosfetDead = true; secs(0.6); CHECK(s.mode == M::Stuck && pdIndex == 0 && vol == 10); tap(OK); hold(OK); CHECK(s.mode == M::Stuck && currentTempTargetDegC == 0 && buzz + beepsHeard > 0); mosfetDead = false; secs(1); hs02SetPDVoltage(3); boot(); CHECK(s.mode == M::Standby);
  noMeter = true; mosfetDead = true; dead = true; secs(5); for (int i = 0; i < 50 && s.mode != M::Stuck; i++) { tip += 8; step(); } CHECK(s.mode == M::Stuck); printf("     without the current sensor: caught at %.0f C\n", tip); tip = 25; mosfetDead = dead = noMeter = false; boot();
  ampZero = 120; secs(5); CHECK(s.mode == M::Standby); // amplifier zero error is not a fault
  tap(OK); secs(20); hold(OK); secs(30); CHECK(s.mode == M::Standby); tap(OK); secs(20); hold(OK); ampZero = 0; // hot tip cooling down
  tip = 25; secs(4); out = true; secs(0.6); dead = true; tip = 300; out = false; secs(5); CHECK(s.mode == M::Standby); dead = false; tip = 25; // hot tip put in
  // hot handle
  handleT = 74; tap(OK); secs(3); CHECK(s.mode == M::Work); handleT = 76; secs(1.5); CHECK(s.mode == M::HotHandle && currentTempTargetDegC == 0); tap(OK); CHECK(s.mode == M::HotHandle); handleT = 60; step(2); tap(OK); CHECK(s.mode == M::Standby); handleT = 43;
  // high voltage, also from a menu
  for (int m = 0; m < 3; m++) { if (m == 1) tap(OK); if (m == 2) hold(OK); vX10 = 240; secs(0.5); CHECK(s.mode == M::HighV && currentTempTargetDegC == 0); tap(OK); CHECK(s.mode == M::HighV); vX10 = 200; step(2); tap(OK); CHECK(s.mode == M::Standby); }
  vX10 = 215; tap(OK); secs(2); CHECK(s.mode == M::Work); vX10 = 200;
  // boost limit
  keysDown = PL; secs(30); CHECK(s.mode == M::Boost); secs(32); CHECK(s.mode == M::Work); secs(20); CHECK(s.mode == M::Work); keysDown = 0; step(2); CHECK(s.mode == M::Work);
  keysDown = PL; secs(1); CHECK(s.mode == M::Boost); keysDown = 0; step(2);
  setSettingValue(EmberBoostSec, 0); keysDown = PL; secs(200); CHECK(s.mode == M::Boost); keysDown = 0; step(2); setSettingValue(EmberBoostSec, 60); hold(OK); CHECK(s.mode == M::Standby);
  // tip profiles
  auto openItemAt = [&](int cat, int i) { hold(OK); tapN(PL, cat); tap(OK); tapN(PL, i); tap(OK); };
  setSettingValue(EmberCal2, 262); openItemAt(0, 6); CHECK(s.key == TIP); tap(PL); tap(OK); CHECK(S(EmberTip) == 1); hold(OK); hold(OK); CHECK(correctTempCx10(2500) == 2500);
  openItemAt(0, 7); CHECK(s.mode == M::Calib); tapN(PL, 5); tap(OK); tapN(MI, 7); tap(OK); tap(OK); CHECK(s.mode == M::CalDone && S(EmberCal1) == 150 && S(EmberCal2) == 262 && S(EmberCalB) == 155 && S((SettingsOptions)(EmberCalB + 1)) == 243);
  tap(OK); hold(OK); hold(OK); CHECK(correctTempCx10(2500) == 2430); setSettingValue(EmberTip, 0); CHECK(correctTempCx10(2500) == 2620); setSettingValue(EmberCal2, 250);
  // tip resistance: different tips, slow transistor, amplifier zero, sagging supply, places of the samples
  for (int volts : {90, 120, 150, 200}) for (double r : {2.0, 2.5, 3.2}) {
    double worst = 0;
    for (int k = 0; k < 6; k++) {
      vX10 = volts; if (volts == 90) setSettingValue(EmberPDVoltage, 0); ohm = r; tip = 25; lateOff = k % 3 * 0.02; ampZero = k * 20; supplyR = k * 0.03; gridPhase = k * 0.0071; secs(8);
      openItemAt(0, 8); CHECK(s.mode == M::TipAsk || !printf("mode %d\n", (int)s.mode)); tap(OK); double top = 0; for (int i = 0; i < 200 && s.mode != M::TipResult; i++) { step(); top = tip > top ? tip : top; }
      const double e = fabs(s.tipMilliohm / 1000.0 / r - 1) * 100; worst = e > worst ? e : worst;
      if (s.mode != M::TipResult || top > 160 || forceX10Watts || hs02RawDuty) { printf("FAIL tip test mode %d peak %.0f\n", (int)s.mode, top); fails++; }
      hold(OK); hold(OK); hold(OK); if (s.mode != M::Standby) { step(3); }
      s.mode = M::Standby; setSettingValue(EmberPDVoltage, 3); vX10 = 200;
    }
    printf("     %4.1f V %.1f ohm: worst error %.1f %%\n", volts / 10.0, r, worst); CHECK(worst < 4);
  }
  ohm = 2.5; lateOff = ampZero = supplyR = gridPhase = 0; tip = 25; secs(10);
  openItemAt(0, 8); tap(OK); secs(4); CHECK(s.mode == M::TipResult); tap(PL); CHECK(s.refSaved && S(EmberRef1) == s.tipMilliohm && S(EmberRef1) > 2400); tap(OK); CHECK(s.mode == M::Menu); hold(OK); hold(OK);
  tap(OK); secs(12); hold(OK); openItemAt(0, 8); tap(OK); CHECK(s.mode == M::TipAsk && forceX10Watts == 0); hold(OK); hold(OK); hold(OK); tip = 25; secs(4);
  openItemAt(0, 8); noMeter = true; tap(OK); secs(6); CHECK(s.mode == M::TipResult && s.tipMilliohm == 0); noMeter = false; tap(OK); hold(OK); hold(OK); CHECK(s.mode == M::Standby); secs(5);
  // weak charger
  {
    auto run = [&](double rs, bool on) { setSettingValue(EmberSag, on); supplyR = rs; power = 0; for (int i = 0; i < 20; i++) { measure(); sagLimit(650); } double lim = 650, low = 1e9; for (int i = 0; i < 2000; i++) { power = lim / 10; measure(); lim = sagLimit(650); if (i > 1000) low = lim < low ? lim : low; } supplyR = 0; return low; };
    const double strong = run(0.1, true), weak = run(1.2, true), offs = run(1.2, false); printf("     limit 65 W: strong charger %.0f W, weak %.0f W, switched off %.0f W\n", strong / 10, weak / 10, offs / 10);
    CHECK(strong == 650 && weak < 560 && weak >= 100 && offs == 650 && !sagging);
  }
  // service page, graph, totals
  openItemAt(3, 7); CHECK(s.mode == M::Standby && s.service); tap(OK); secs(5); CHECK(s.mode == M::Work && s.service && s.ampsX100 > 0); hold(OK); CHECK(s.mode == M::Standby && s.service); hold(OK); CHECK(s.mode == M::Menu && !s.service && s.sel == 7); hold(OK); hold(OK); CHECK(s.mode == M::Standby);
  openItemAt(3, 7); tap(OK); out = true; secs(0.5); out = false; CHECK(s.mode == M::NoTip && !s.service); step(2);
  { const uint32_t a = S(EmberTotHours) * 3600 + S(EmberTotSec), w0 = S(EmberTotWh) * 100 + S(EmberTotCWh); tap(OK); secs(3000); hold(OK); if (s.mode == M::Menu) hold(OK); const uint32_t b = S(EmberTotHours) * 3600 + S(EmberTotSec), w1 = S(EmberTotWh) * 100 + S(EmberTotCWh); printf("     an hour of work: %u s, %.2f Wh\n", b - a, (w1 - w0) / 100.0); CHECK(b - a >= 1798 && b - a <= 1802 && w1 > w0); loadSettings(); CHECK(S(EmberTotHours) * 3600u + S(EmberTotSec) == b); }
  openItemAt(3, 6); CHECK(s.mode == M::Stats); shot("uk_28_stats_real"); tap(OK); hold(OK); hold(OK); CHECK(s.mode == M::Standby);
  setSettingValue(EmberView, 1); shot("uk_33_graph0"); tip = 25; secs(20); tap(OK); secs(3); shot("uk_33_graph1"); secs(9); shot("uk_33_graph2"); secs(20); for (int i = 0; i < 100; i++) { tip -= i < 50 ? 2.2 : 0; step(); } secs(3); shot("uk_33_graph3"); keysDown = PL; secs(4); shot("uk_33_graph4"); keysDown = 0; step(2); hold(OK); setSettingValue(EmberView, 0); shot("uk_33_normal"); CHECK(s.mode == M::Standby); tip = 25; secs(5);

  // drops
  for (int m = 0; m < 4; m++) {
    if (m) tap(OK);
    if (m == 2) { keysDown = PL; secs(1); CHECK(s.mode == M::Boost); }
    if (m == 3) { hold(MI); secs(5); lastMovementTime = tick; CHECK(s.mode == M::Sleep); }
    hs02Dropped = true; step(); CHECK(s.mode == M::Dropped && currentTempTargetDegC == 0);
    keysDown = 0; lastMovementTime = tick; secs(3); CHECK(s.mode == M::Dropped && currentTempTargetDegC == 0); // moving it does not restart heating
    tap(OK); CHECK(s.mode == M::Standby && currentTempTargetDegC == 0);
  }
  hold(OK); hs02Dropped = true; step(); CHECK(s.mode == M::Menu && !hs02Dropped); hold(OK); CHECK(s.mode == M::Standby);
  {
    // Vertical force in g over time, sampled every 11 ms with some noise
    auto run = [](std::function<double(double)> f, double T) { DropDetector d; int n = 0; for (double t = 0; t < T; t += 11) { const double a = f(t); n += d.update(1000 + t, (int)(120 * sin(t)), (int)(4096 * a * 0.6), (int)(4096 * a * 0.8) + 40, 4096); } return n; };
    auto fall = [](double cm, double rest) { const double ms = sqrt(2 * cm / 981) * 1000; return [=](double t) { return t < 300 ? 1.0 : t < 300 + ms ? rest : t < 320 + ms ? 2.0 : 1.0; }; };
    for (int cm : {10, 20, 40, 75, 100}) { const int n = run(fall(cm, 0.05), 1500); printf("     fall %d cm: %d\n", cm, n); CHECK(n == 1); }
    CHECK(run(fall(75, 0.3), 1500) == 1);  // held back by the cable
    CHECK(run(fall(3, 0.05), 1500) == 0);  // put down carelessly
    CHECK(run([](double) { return 1.0; }, 60000) == 0);
    for (double g : {0.3, 0.6, 0.9}) for (double hz : {1.0, 2.0, 4.0, 8.0}) if (g < 0.9 || hz > 2) CHECK(run([=](double t) { return 1 + g * sin(t / 1000 * hz * 6.2832); }, 20000) == 0); // waving it about; slow swings of 0.9 g are close to a real fall and do trigger
    DropDetector d; int n = 0; for (int t = 0; t < 5000; t += 11) n += d.update(t, -1, -1, -1, 4096) + d.update(t, 0, 0, 0, 4096); CHECK(n == 0); // sensor stopped answering
  }

  // charger test and power loss
  CHECK(s.mode == M::Standby); open(1, 2); CHECK(s.mode == M::AdaptAsk); tap(OK); double top = 0; for (int i = 0; i < 20 * 25; i++) { step(); top = tip > top ? tip : top; }
  CHECK(s.mode == M::Adapt); const int w = s.adaptW; tick += 3000; boot(); CHECK(s.mode == M::Adapted && S(PowerLimit) >= w - 4 && S(PowerLimit) < w); printf("     limit %d after stopping at %d W, tip peaked at %.0f C\n", S(PowerLimit), w, top); leave(); hold(OK);
  CHECK(s.mode == M::Standby); open(1, 2); tap(OK); top = 0; for (int i = 0; i < 200 * 25 && s.mode == M::Adapt; i++) { step(); top = tip > top ? tip : top; } CHECK(s.mode == M::Adapted && S(PowerLimit) == 100 && top < 400 && forceX10Watts == 0); printf("     full run: tip peaked at %.0f C\n", top); leave(); hold(OK); setSettingValue(PowerLimit, 65);
  tap(OK); secs(15); boot(); CHECK(s.mode == M::Overload); tap(OK); CHECK(s.mode == M::Edit && s.key == LIMIT); tap(OK); leave();
  tap(OK); secs(5); tip = 40; boot(); CHECK(s.mode == M::Standby); // simply unplugged and cooled down
  tap(OK); secs(1); tick += 3000; CHECK(!heaterAllowed()); step(); CHECK(heaterAllowed()); hold(OK); // frozen interface

  // reset
  setSettingValue(PowerLimit, 20); open(3, 8); CHECK(s.mode == M::Reset && !s.yes); tap(OK); CHECK(s.mode == M::Menu && S(PowerLimit) == 20); tap(OK); tap(PL); tap(OK); CHECK(s.mode == M::Edit && s.key == LANG && S(PowerLimit) == 65); tap(OK); CHECK(s.mode == M::Standby);

  gallery(); setSettingValue(EmberLanguage, 1); gallery(); CHECK(missingGlyphs == 0);
  printf(fails ? "%d FAILED\n" : "all passed\n", fails);
  return fails != 0;
}
