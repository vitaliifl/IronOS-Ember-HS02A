# Ember for FNIRSI HS-02A

**[Українською](README.uk.md)**

Open-source firmware for the FNIRSI HS-02A soldering iron with a new colour interface in Ukrainian and English, built on [bugparty/IronOS](https://github.com/bugparty/IronOS).

> ## Read before installing
> - It behaves very well on the author's own iron, but that does not guarantee the same on yours.
> - The author may or may not maintain it. No support is promised.
> - **The author accepts no responsibility for installing or using it.** It comes without any warranty. Any damage to the iron, charger, workpiece, property or health is at your own risk.
> - A soldering iron is a heater. Do not leave it powered unattended.

![Ready screen on a real iron](docs/ember/photo_ready.jpg)

![Heating on a real iron](docs/ember/photo_heating.jpg)

![Menu on a real iron](docs/ember/photo_menu.jpg)

![Main screens](docs/ember/main_en.png)

![Calibration, auto-tune and protections](docs/ember/service_en.png)

![Graph, statistics, tip check and service screen](docs/ember/tools_en.png)

<details><summary>Menus</summary>

![Menus](docs/ember/menu_en.png)
</details>

*The photos show a real HS-02A. The flat screen sheets are rendered from the interface code, and their values are examples.*

## Stock firmware and Ember

Based on the [HS-02 stock firmware manual](https://storage.eleshop.eu/files/HS-02-_Manual.pdf); newer stock versions may differ. The author confirmed on their own iron that it has no boost, protections or Ukrainian. "—" means the manual does not describe the feature.

| Feature | Stock | Ember 0.5 |
|---|---|---|
| 100–450 °C, 3 presets, 1–50° step | yes | yes |
| PD voltage 9 / 12 / 15 / 20 V | yes | yes |
| Power limit | 10–100 % | 10–100 W |
| Charger auto-tune | yes | yes |
| Sleep and auto-off | yes | yes, plus motion sensitivity 1–9 |
| Three-point calibration | yes | yes, separate for 4 tips |
| Hand, °C/°F, volume, brightness, factory reset | yes | yes |
| Ukrainian language | no | yes |
| Boost with a time limit | no | yes |
| Graph, Wh statistics, service screen | — | yes |
| Tip resistance check | — | yes |
| Low voltage protection | warning below 9 V | heating switched off |
| Drop, hot handle, above 23 V, stuck MOSFET, shorted tip protections | no | yes (all but drop tested in simulation only) |
| Weak charger mode (less power when voltage sags) | — | yes |
| Open source | — | yes, GPLv3 |
| Support and warranty | from the manufacturer | none promised |

## Installing

Download `HS02_EN_firmware.bin` from [Releases](../../releases). **Do not rename it**, the bootloader ignores any other name.

1. Get the stock HS-02A firmware from FNIRSI first, so you can go back.
2. Turn the iron off. Hold **OK** and connect USB-C. A `BOOTLOADER` drive appears.
3. Copy `HS02_EN_firmware.bin` to the drive.
4. **Without unplugging, copy the same file a second time** and replace it.
5. If the old firmware still starts, repeat.

Flashing has been done successfully from Windows. To go back, flash the stock file the same way. Settings are reset on the first start, and you are asked to pick a language. HS-02A only.

## New in 0.5

- **Motion sensitivity** 1–9 (Sleep menu). Tap the table while editing and the screen shows whether the iron notices.
- **4 tip profiles**, each with its own three-point calibration (Soldering → Tip). Your old calibration stays with tip 1.
- **Tip check**: heater resistance (Soldering → Tip check, tip no warmer than 60 °C). The "+" arrow saves the value as a reference. Within ±5 % of it the tip reads as normal, within ±10 % as changed, beyond that as high or low. The absolute ohms have not been compared with a meter, so compare against your own reference.
- **Service screen** (System → Service): voltage, current, watts, tip and handle temperature, accelerometer. OK toggles heating, hold OK to leave.
- **Graph** of temperature and power as an alternative main screen (System → Screen).
- **Statistics**: soldering time and Wh since power-on and in total. The since power-on values also show on the main screen.
- **Weak charger** (Power menu, off by default): lowers the power when the voltage sags under load.
- **Boost limit** (60 s by default) and three new protections, see the table below.

## What is changed compared with bugparty/IronOS

**Interface**
- The whole interface is new: a three-button state machine with its own fonts and icons, black, white and orange
- Ukrainian and English, left or right hand (flips screen and buttons), °C or °F
- Three presets, boost, PD voltage choice, power limit in watts, charger auto-tune
- Three-point temperature calibration, sleep and auto-off timers
- Sound volume, brightness, factory reset, About screen with the detected motion sensor

**Hardware support**
- PD voltage selection 9 / 12 / 15 / 20 V through the CH224K, applied from saved settings at power-on
- MSA311 accelerometer (newer boards); SC7A20 and LIS drivers enabled
- Thermocouple amplifier gain set to 52, as measured on a 02A_V0.1 board
- Colour and button mapping corrected on real hardware
- Buzzer with adjustable volume
- Keep-alive power pulses are off by default, so the tip is not fed while heating is off

## Protections

| Protection | What triggers it | What happens |
|---|---|---|
| Shorted tip (new) | current near full scale of the 10 mΩ shunt, about 13 A, two readings in one cycle | heater off and locked; remove the tip, then OK |
| Overheat (new) | reading above 490 °C for about 1.2 s | heater off; unplug the power |
| Not heating (new check) | full heating for 8 s while still below 120 °C with almost no rise, or the thermal runaway counter | heater off |
| No tip (new screen) | tip not detected | heating stops; returns to Ready when inserted |
| Drop (new in 0.4) | near weightlessness for 0.11 s followed by an impact, or for 0.22 s without one | heater off; check the tip, then OK. Moving the iron does not restart heating |
| Low voltage (new) | below 7.5 V on the 9 V setting, below 9 V otherwise | heater off |
| Charger dropout (new) | power vanished in the middle of heating | after restart, offers to lower the power limit |
| Frozen interface (new) | interface not updated for 2 s | heater off |
| Stuck MOSFET (new in 0.5) | more than 1.5 A with heating off, or the tip heats by itself | alarm asking to unplug, 9 V requested. The firmware cannot break the circuit |
| Hot handle (new in 0.5) | processor in the handle at 75 °C or more | heater off |
| Input too high (new in 0.5) | above 23 V | heater off |
| Boost limit (new in 0.5) | boost longer than the set time, 60 s by default | back to the normal temperature |
| Sleep and auto-off | no movement or button presses | lower temperature, then off |
| Menu timeout | 1 minute without buttons | back to Ready, unsaved edit is cancelled |
| From IronOS | PWM safety timer, hardware watchdog, 450 °C cap, gentle 5 °C/s ramp above 350 °C | |

**The shorted tip, stuck MOSFET, hot handle and input too high protections have only been tested in simulation. Do not test them on purpose.**

## Buttons

Left and right are the two arrow buttons. A "hold" is about half a second.

| Where | OK | Hold OK | Left / right | Hold |
|---|---|---|---|---|
| Ready | start heating | menu | target temperature down / up | both arrows: menu |
| Soldering | next preset | stop heating | target temperature down / up | right: boost, left: sleep, both: menu |
| Sleep | wake | menu | wake | |
| Menu | open | back | up / down the list | both: home screen |
| Editing a value | save | cancel | change | |

Boost lasts while the right button is held, but no longer than the boost limit.

## Screens

- **Ready**: tip temperature, target, active preset (1 2 3), input voltage
- **Heating / Soldering**: the same plus a power bar against your limit and the current watts
- **Boost**: orange screen with the boost target
- **Sleep**: grey temperature and the held temperature. Moving the iron or pressing a button wakes it

## Settings

| Menu | Item | Range | Default |
|---|---|---|---|
| Soldering | Presets 1 / 2 / 3 | 100–450 °C | 300 / 330 / 360 |
| | Boost | 250–450 °C or off | 420 |
| | Boost limit | 10–120 s or off | 60 s |
| | Step | 1–50 ° | 5 |
| | Tip | 1–4 | 1 |
| | Tip check | | |
| | Calibration | see below | |
| Power | PD voltage | 9, 12, 15, 20 V | 20 V |
| | Power limit | 10–100 W | 65 W |
| | Auto-tune | see below | |
| | Weak charger | yes, no | no |
| Sleep | Sleep after | 1–60 min or off | 30 |
| | Turn off after (counted in sleep) | 1–60 min or off | 30 |
| | Sleep temperature | 100–200 °C | 150 |
| | Motion sense | 1–9 | 7 |
| System | Language | Ukrainian, English | Ukrainian |
| | Hand | right, left | right |
| | Units | °C, °F | °C |
| | Sound | 1–10 or off | 5 |
| | Brightness | 1–10 | 10 |
| | Screen | normal, graph | normal |
| | Statistics, Service | | |
| | Factory reset, About | | |

Change the PD voltage with a cold tip, and only to what your power supply can deliver.

## Temperature calibration

You need a soldering tip thermometer, or a multimeter with a thin thermocouple.

1. Menu → Soldering → Calibration. The iron heats to the first point, 150 °C.
2. Wait until the reading is stable. Put a little solder on the tip and measure it.
3. Use left / right until the **orange** value on the right (meter) matches your thermometer. The white value is what the iron itself reads.
4. Press OK. Repeat for 250 °C and 350 °C.
5. After the third OK the three points are saved.

Each point can be corrected by up to 60 °C. Hold OK to cancel and keep the old calibration. It also cancels after 10 minutes without movement or buttons.

## Power limit auto-tune

Finds how much your charger can give. Start with a cold tip and do not touch it. The iron sends short pulses of growing power from 10 to 100 W. If the charger trips, the iron restarts and sets a limit slightly below that point.

## Not yet verified on hardware

Shorted tip, stuck MOSFET, hot handle and input too high protections, the absolute accuracy of the tip resistance reading, and MSA311 support (the author has no iron with this sensor).

## Build

```
cd source && make model=HS02 firmware-EN
```

The result is `source/Hexfile/HS02_EN_firmware.bin`. Interface checks on a computer: `tools/ember/run.sh`.

## Credits and license

Based on [Ralim/IronOS](https://github.com/Ralim/IronOS), [PanKleszcz/IronOS](https://github.com/PanKleszcz/IronOS), [ok2cm/IronOS](https://github.com/ok2cm/IronOS) and [bugparty/IronOS](https://github.com/bugparty/IronOS). GPLv3 unless noted elsewhere, see [LICENSE](LICENSE). Fira Sans font: SIL Open Font License, see [OFL.txt](tools/ember/OFL.txt). Not affiliated with FNIRSI.
