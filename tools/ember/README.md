# Ember

A three-button colour interface for the FNIRSI HS-02A, on top of the bugparty/IronOS port.

- `source/Core/Threads/UI/ember/EmberUI.cpp`: every screen and all the button logic.
- `gen_font.py`: regenerates `EmberFont.hpp`. Run it after changing any on-screen text.
- `run.sh`: compiles the interface for a computer, runs scripted checks (buttons, sleep, faults,
  calibration, charger test) and saves every screen; `sheet.py` puts them on one picture.

Build: `cd source && make model=HS02 firmware-EN`, then flash `Hexfile/HS02_EN_firmware.bin`.
`EMBER_UI` in `BSP/Fnirsi/configuration.h` switches back to the original interface.

Not verified on hardware yet: shorted tip, stuck MOSFET, hot handle and input too high protections,
absolute accuracy of the tip resistance reading, MSA311 accelerometer support.
