// Heater current and supply voltage while the heater pulse is on.
#pragma once
#include <stdint.h>

struct Hs02Load {
  uint32_t i, v; // sums of LOAD_SAMPLES 12-bit readings
  uint16_t duty; // TIM1 compare value of this pulse, 128 = always on
  uint16_t seq;  // grows by one with every measured 50 ms cycle
};
// The ADC takes one current sample every 126 us and the heater PWM repeats every 50 us, so the
// samples fall on 25 different places of the PWM period. 200 samples are 8 whole rounds of them.
constexpr uint32_t LOAD_SAMPLES  = 200;
constexpr uint32_t LOAD_UA_COUNT = 3360; // uA per count on the 10 mOhm shunt, taken from the rusty-iron firmware

bool hs02GetLoad(Hs02Load &out); // false until the first cycle is measured

inline uint32_t loadMilliamps(uint32_t sum) { return sum / 8 * (LOAD_UA_COUNT / 8) / (LOAD_SAMPLES / 8 * 1000 / 8); }
inline uint32_t loadVoltsX10(uint32_t sum, uint16_t divider) { return sum * 48 / LOAD_SAMPLES / divider; } // same scale as getInputVoltageX10()
