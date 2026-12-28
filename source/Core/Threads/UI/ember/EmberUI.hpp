// Ember: a three-button colour interface for the FNIRSI HS-02A.
#pragma once
#include "configuration.h"
#ifdef EMBER_UI
#include "FreeRTOS.h"
#include <stdint.h>

namespace Ember {
enum class Mode : uint8_t { Boot, Standby, Work, Boost, Sleep, Menu, Edit, Calib, CalDone, AdaptAsk, Adapt, Adapted, Reset, About, Stats, TipAsk, TipTest, TipResult, NoTip, LowV, Short, Over, NoHeat, Overload, Dropped, Stuck, HotHandle, HighV };
enum Item : uint8_t { P0, P1, P2, BOOST, STEP, CALIB, VOLT, LIMIT, ADAPT, SLEEPMIN, OFFMIN, SLEEPT, LANG, HAND, UNIT, VOL, BRIGHT, RESET, ABOUT, BMAX, TIP, TIPTEST, SAG, SENS, VIEW, STATS, SERVICE };

struct State {
  Mode     mode    = Mode::Boot;
  int8_t   cat     = -1; // -1: root of the menu
  uint8_t  sel     = 0;
  Item     key     = P0;
  bool     yes     = false; // reset confirmation
  bool     fresh   = false; // first start or after a reset: language comes first
  uint8_t  cal     = 0;
  uint16_t meas    = 150;
  uint8_t  adaptW  = 10;
  uint16_t cur     = 25; // displayed tip temperature, C
  uint16_t watts   = 0;
  uint16_t voltsX10 = 200;
  uint16_t ampsX100 = 0;     // average heater current
  uint16_t handle   = 25;    // C, the sensor inside the processor
  uint16_t tipMilliohm = 0;  // result of the tip test, 0: failed
  bool     refSaved = false;
  bool     service  = false; // the service page is shown instead of the main screen
};

// Heater requests read by the PID thread.
extern volatile TickType_t lastFrame;      // the heater is cut when the interface stops drawing
extern volatile uint16_t   forceX10Watts;  // open-loop pulse used by the charger test, 0 = off
extern volatile bool       rawTemperature; // calibration is running: ignore the stored correction
extern volatile bool       sagging;        // the power is being held down because the supply sags
bool                       heaterAllowed();
int32_t                    sagLimit(int32_t limitX10); // called by the PID thread once per cycle
int32_t                    correctTempCx10(int32_t tempCx10); // user three-point calibration

void start();  // called once from the GUI thread
void frame();  // one 40 ms step: buttons, logic, drawing
void draw();   // drawing only (also used by the host tests)
extern State   s;
extern uint8_t fb[160 * 80 / 2]; // 4 bits per pixel
extern const uint16_t palette[16];
} // namespace Ember
#endif
