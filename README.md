# nu-esphome

[![last commit](https://img.shields.io/github/last-commit/NuGundam/nu-esphome/main?label=last%20commit&color=6fb0ff)](https://github.com/NuGundam/nu-esphome/commits)
[![licence](https://img.shields.io/github/license/NuGundam/nu-esphome?label=licence&color=6fb0ff)](LICENSE)
[![esphome](badges/esphome.svg)](https://esphome.io)

**The ESPHome firmware behind one Home Assistant house: 22 devices for air quality, HVAC zoning, presence and more.**

Everything here is a real config from a working house, not an example. Most of these started
from stock firmware or a sensor on a breadboard and grew whatever the house turned out to need:
radar logic that copes with people sitting still, air quality scores the EPA would recognise,
and failsafes for when Home Assistant goes away.

---

## The devices

| Device | What it does | Hardware | Where |
|---|---|---|---|
| [`main-zone-controller`](#main-zone-controller) | Drives 15 HVAC dampers | ESP32, 4x PCF8574 | Attic |
| [`nu-esp32-s3-1`](#nu-esp32-s3-1-fresh-air-aqi) | Fresh-air intake air quality and duct fan | ESP32-S3, SEN5x, AC Infinity T8 | Attic |
| [`nu-aqi-1`, `2`, `4`, `5`, `6`](#nu-aqi-1-2-4-5-6) | Room air quality | ESP32-S3, SHT40, SGP41, SCD40 | Loft, Office 3, Bedroom 2, Master Bedroom, Office 2 |
| [`nu-aqi-3`](#nu-aqi-3) | Room air quality with a web dashboard | Arduino Nano ESP32, SEN66 | Office 1 |
| [`nu-aqi-desk`](#nu-aqi-desk) | Stand-alone air quality desk unit with a 5" touch screen and its own web page; works without Home Assistant | Elecrow CrowPanel Advance 5.0 (ESP32-S3), SEN66 | Desk or nightstand |
| [`airgradient-loft`, `airgradient-kitchen`](#airgradient-loft-airgradient-kitchen) | AirGradient ONE on local firmware | AirGradient I-9PSL | Loft, Kitchen |
| [`nu-presence-1`, `2`](#nu-presence-1-2) | 60 GHz presence, breathing and light, with a web page | Seeed MR60BHA2 kit | Loft, not installed yet |
| [`nu-presence-24ghz-1`](#nu-presence-24ghz-1) | 24 GHz presence with its own screen and a tuning page | Waveshare ESP32-S3-LCD-1.47B, LD2410C | Family Room |
| [`nu-presence-24ghz-2`](#nu-presence-24ghz-2) | 24 GHz multi-person tracking with a room map | Apollo MTR-1, LD2450 | TV Loft |
| [`nu-trash-1`](#nu-trash-1) | Odor watch inside the kitchen trash cabinet | ESP32-S3 Super Mini, SGP41, BME688, AGS10 | Kitchen |
| [`nu-masterbath-1`](#nu-masterbath-1) | Bathroom air quality and multi-person tracking with zones, on a touch screen | ESP32-2432S028R display, SEN54, LD2450 | Master Bathroom |
| [`nu-garage-1`](#nu-garage-1) | Garage air quality and 24 GHz presence | ESP32-S3 Super Mini, SEN55, LD2410C | Garage |
| [`nu-range-hood`](#nu-range-hood) | Three-speed kitchen hood | ESP32-S3, relays | Kitchen |
| [`nu-thread-1`](#nu-thread-1) | Soil moisture over Thread | ESP32-H2 | Dining Room |
| [`nu-wt-1`](#nu-wt-1) | Water pump on a relay | ESP32-C6 | Dining Room |
| [`nu-test-1`](#nu-test-1) | Bench test board | Arduino Nano ESP32, SHT4x | Closet |

---

## HVAC

### main-zone-controller

Opens and closes 15 motorised dampers, one per room plus fresh air, so Home Assistant can send
heating and cooling only where it's needed.

- Each damper is a Home Assistant `valve`. The dampers have no position feedback, so a timer
  tracks where each one should be, and any position can be requested.
- Relays run through two PCF8574 output expanders. Two more read the zone board's inputs.
- A 1-Wire sensor measures main duct temperature. Its 5-minute delta is computed on the device with
  Home Assistant's `statistics` rules ([`nuaqi_stats.h`](nuaqi_stats.h)).
- A moving damper reports its position at the start, every 5 seconds and at the stop, not every
  second, which keeps the recorder small.
- **Failsafe:** if Home Assistant is gone for 30 minutes, the zone dampers open and fresh air
  closes, so the system keeps working on its own.
- The 15 valve blocks are generated. The Python generator is in a comment at the bottom of the file.
- An `Erase saved settings` button clears the settings storage. It filled up with old keys once, and
  nothing new could be saved until it was erased.

### nu-esp32-s3-1 (fresh-air-aqi)

Sits on the fresh-air intake. It measures what's coming in from outside and runs the fan that
pulls it.

- A Sensirion SEN5x reads PM, VOC, NOx, temperature and humidity behind the intake filter.
- Runs an AC Infinity CLOUDLINE PRO T8 duct fan through a Controller 69 Pro over Bluetooth, with
  no cloud. The protocol is in [`aci.h`](aci.h), ported from
  [hunterjm/ac-infinity-ble](https://github.com/hunterjm/ac-infinity-ble).
- Reads the fan controller's duct probe. If no data arrives for 60 seconds, the probe goes
  unavailable, so nothing acts on a frozen reading.
- **Failsafe:** if Home Assistant is gone for 30 minutes, the fan turns off. Otherwise it would hold
  its last speed and keep pulling in outdoor air with nothing watching humidity or air quality.
- The 1-hour deltas (AH, PM AQI, NOx, VOC, PM1/2.5/4/10) are computed on the device with Home
  Assistant's `statistics` rules ([`nuaqi_stats.h`](nuaqi_stats.h)). A "Quiet Publishing" switch also
  widens the steps the duct probe reports in.

---

## Air quality

### nu-aqi-1, 2, 4, 5, 6

The room sensor. One shared package, [`common/nuaqi-common.yaml`](common/nuaqi-common.yaml), holds
all the logic, and each device file is a few lines of names and keys.

- SHT40 temperature and humidity, SGP41 VOC and NOx, SCD40 CO2.
- Two VOC sensors: "VOC Index" is smoothed for trends (one value per 100 s), "VOC Fast" is the
  same index before smoothing (read every 10 s), so a short event shows up quickly and you can
  see which room moved first.
- A single combined air quality level drives a colour LED, so you can see the room at a glance.
- The LED dims at night, based on sunset and sunrise.
- Temperature is corrected for the heat the board itself gives off, and the correction follows
  how hot the chip is running, with a 20-minute lag because the sensor warms more slowly than the chip.
- Feels-like temperature, absolute humidity, and a CO2 recalibration button.
- Short-window averages and deltas (CO2 Delta, CO2 Short, AH Short, AH Delta, VOC/NOx Delta and Short, VOC Stats)
  are computed on the device from every 10 s reading ([`nuaqi_stats.h`](nuaqi_stats.h)), using the same rules as Home
  Assistant's `statistics` sensor, so Home Assistant no longer has to.
- A "Quiet Publishing" switch sends a reading only when it has moved by a small step (0.05 °C,
  0.2 % RH, 3 ppm CO2, ...). It cuts the rows these units write to the recorder by about 75 %.
- The LED's pulse and warm-up blink draw their own fade every frame, with gamma and temporal
  dithering, so the dim ends of a fade don't step.
- The sensors can sit behind a TCA9548A multiplexer (the default) or share one I2C bus: a
  single-bus unit sets `sht_bus`, `scd_bus` and `sgp_bus` to `i2c0` and removes `tca9548a`, as in
  [`nu-aqi-5.yaml`](nu-aqi-5.yaml).

### nu-aqi-3

The bigger sibling, built around a Sensirion SEN66 with PM, CO2, VOC, NOx, temperature and humidity
in one sensor.

- The PM score is the real EPA NowCast: a 12-hour weighted average of PM2.5 and PM10 on the
  May 2024 breakpoints.
- Humidity is recalculated after the temperature correction, so absolute humidity stays right.
- CO2, VOC, NOx and PM AQI deltas (30-minute window), VOC Stats (the VOC mean) and 3-minute shorts are computed on the device
  with Home Assistant's `statistics` rules, with a "Quiet Publishing" switch for them.
- Runs its own web dashboard on port 8080 ([`custom_web.h`](custom_web.h)) instead of the ESPHome
  `web_server`: every entity of the unit on one dark page that also fits a phone.
- The main loop builds the page's JSON every 2 s and the web task only hands it out, so no state
  is read across threads. The unit keeps 2 h of one-minute history, which gives the page
  sparklines, a 10-minute change and a 2 h low/high as soon as it opens.
- The page is 18 KB, is sent with an ETag (a reload costs a 304), polls every 4 s and stops while
  the tab is hidden.
- The page's Settings panel can change the two switches, the status light and the two
  temperature-offset numbers. It opens locked and locks again 2 min after the last change. The
  web task only queues a change (`POST /set`, which needs a custom header so another website
  cannot send one); the main loop performs it and values are clamped to each number's limits.
- The same panel has a Restart button: it needs Unlock and a second tap within 5 s. The unit
  answers the page first and restarts 1.5 s later; the page reconnects by itself.
- Tuned for heat: 80 MHz CPU and low Wi-Fi power, because a warm board reads the air wrong.
- Two VOC sensors: "VOC" is smoothed for trends, "VOC Fast" is the same index before smoothing,
  so a short event such as a spray shows up within seconds.

### nu-aqi-desk

A Sensirion SEN66 behind an Elecrow CrowPanel Advance 5" touch screen, used upright (480x800). It is
made as a gift for a home without Home Assistant: it works alone, and Home Assistant can adopt it
later. Files: [`nu-aqi-desk.yaml`](nu-aqi-desk.yaml), [`nu_desk.h`](nu_desk.h),
[`nu_weather.h`](nu_weather.h), [`nu_web.h`](nu_web.h), [`nu_web_page.h`](nu_web_page.h),
[`nu_pic.h`](nu_pic.h), [`nu_sd.h`](nu_sd.h), [`nu_tz.h`](nu_tz.h).

- A ring shows the worst of CO2, PM2.5, VOC and NOx; eight tiles add temperature, humidity,
  absolute humidity and dew point. Tap a tile or the ring for a 24-hour graph, the recommended
  indoor range as a colour bar, and one line on what the reading means.
- A line under the ring says what to do, and uses the outdoor weather and air quality
  (Open-Meteo, no key) to tell whether opening a window helps.
- Mold watch counts the damp hours of the last day. This is a rule of thumb, not a standard.
- Set-up is a hotspot with a QR code and steps on the screen, shown by itself on the first start.
  The phone gets a set-up page made for this unit, which says when a password is wrong. Once
  connected, a second QR code opens the readings. With no Wi-Fi it still measures; the clock then
  needs the RTC coin cell.
- **Sign-in message on phones** (v0.20.0): after joining the hotspot, a phone offers "Sign in to
  network", as in a hotel. For this the hotspot uses 4.3.2.1 (`setup_ip`), because newer Android
  phones ignore a set-up page at a private address. On Android, the network's "Manage router" opens
  the same page. The unit shows its IP address instead of the slower `.local` name.
- **Update page** (v0.9.1): `/firmware` on the unit installs a new version from a file, with no
  ESPHome needed. It takes the build's `firmware.ota.bin` and checks that the file is for this unit
  before sending it. There is no password, so anyone on the same network can use it.
- **What it means** (v0.11.0): every reading has a colour bar and a list of its bands with range and
  meaning, the recommended level and a note on the sensor, on the screen and on the web page. One
  table in `nu_desk.h` feeds both. The CO2, PM2.5 and NOx limits are stricter than before: CO2 is
  Moderate from 800 ppm, PM2.5 from 9 ug/m3 and NOx from an index of 10.
- **Photo screensaver** (v0.12.0): add a photo on the web page and it is cropped to fit the screen
  there. The unit picks light or dark text for the photo and moves the text to a calm part of it.
- **Slideshow** (v0.13.0): with a FAT32 microSD card it holds up to 1000 photos, changed every 1, 5,
  15 or 60 minutes or at each start, in order or shuffled. Set the board's function switch to
  "TF Card" as printed on the board; the speaker cannot be used then. Tested with a 32 GB card on
  one board. Taking the card out while it runs is untested. No photos are included here.
- **Particle sizes** (v0.14.0): the PM2.5 page lists PM1, PM2.5, PM4 and PM10 with a scale, how much
  each matters and what it comes from. The PM tile shows the size of most concern at the moment,
  smoothed so it does not jump about. The rating still uses only PM2.5 and PM10; the PM1 and PM4
  scales are estimates, as no official limits exist for homes.
- **Night hours**: any start and end time, or automatic from dusk to dawn at your town (v0.17.0;
  sun times from Open-Meteo, kept when the internet is down). They drive the dimming and the
  automatic theme, and can hide the photos at night.
- **Several units on one network** (v0.18.0): one firmware file for all. Each unit adds the end of its
  MAC address to its web address (`nu-aqi-desk-a1b2c3.local`) and to its set-up hotspot
  (`Nu-AQI-Setup-B2C3`). A name of your own can be set on the web page.
- **Time zone** (v0.18.0): the clock follows the town set for the weather, with daylight saving, also
  without internet. Until a town is set it uses `timezone` in `substitutions`.
- Its own web page on port 80: the same readings and graphs, settings, city search for the
  weather. US ZIP codes are looked up at Zippopotam.us, other places at Open-Meteo.
- Light, dark or automatic theme, 12/24-hour clock, night dimming, a screensaver that moves so the
  panel does not burn in, Forget Wi-Fi and Factory reset with a second confirmation.
- Factory reset asks whether to keep or delete the photos (v0.19.0). Keeping them is
  tested on a real unit; deleting them is not yet.
- A hidden expert page (hold the version line in Settings; click it 5 times on the web page, which
  counts down the clicks) has corrections for each reading and the CO2 fresh-air calibration.
- **Device info** (v0.10.0): expert mode lists the firmware, chip, memory, sensor serial number,
  Wi-Fi signal and last restart. Settings show the brightness in use now, and Wi-Fi strength is
  given in words.
- The panel is landscape and is rotated in software, so a full frame takes about 0.1 s. Settings
  and the guide are therefore tap-through pages instead of scrolling lists. The draw buffer is
  kept at 12 % so it stays in internal RAM.
- The hotspot password in the yaml is the default shown on the unit's own screen. Change it in
  `substitutions` if you build one.

### airgradient-loft, airgradient-kitchen

AirGradient ONE units moved from stock firmware to ESPHome with no cloud posting. Shared logic is in
[`common/airgradient-one-common.yaml`](common/airgradient-one-common.yaml).

- Uses the same scoring as `nu-aqi-3`: the worst of VOC, CO2, NOx and NowCast PM.
- PM2.5 keeps the EPA 2021 correction the stock firmware uses.
- "VOC Fast" reports the VOC index every 10 s when it moves, for short events such as cooking;
  "VOC index" and "NOx index" still send one value a minute.
- The 11-LED bar works like the stock one: it starts with one LED at the far left and adds more
  as the air gets worse, moving through the AQI colours.
- The OLED level text follows the bar, so the words and the colour always agree. Both wait until
  the reading is clearly below a line before stepping down.
- The OLED stays, a blue LED sweeps during warm-up, and a test button walks the bar through every level.
- An HVAC page on the OLED shows what the house HVAC is doing (from Home Assistant): a fan that spins
  while the blower runs, the main run (heating, free cooling, cooling, duct purge, fresh air or fan) and
  how long it has lasted. While the HVAC runs, the far-right LED breathes in that run's colour.
  Each run has one colour (heating red, free cooling green, cooling blue, purge violet), and
  humidifier misting shows as a mist white.
- The Kitchen unit adds a range hood page ([`common/airgradient-hood-page.yaml`](common/airgradient-hood-page.yaml)):
  a hood drawing whose fan turns and whose air rises faster at each speed, the speed, how long it has run,
  and why it is on (cooking, oven door, clearing VOC/PM, humidity, fresh-air balance, ...), read from a
  Home Assistant template sensor that follows the hood automation's own rules.
- The 1-hour, 5-minute and 10-minute averages and their deltas (CO2, humidity, temperature, VOC,
  NOx, PM0.3/1/2.5/10), plus the 3-minute shorts, are computed on the device with Home Assistant's
  `statistics` rules ([`nuaqi_stats.h`](nuaqi_stats.h)), keeping every sample in the window like Home
  Assistant does. A "Quiet Publishing" switch sends them only when they move by a small step.
- Pins and the EPA formula come from
  [MallocArray/airgradient_esphome](https://github.com/MallocArray/airgradient_esphome), copied in
  so a build never pulls remote code.

### nu-trash-1

A small unit inside the kitchen trash cabinet that watches for odor. Home Assistant compares it
with the kitchen sensor and logs odor events; the yaml only measures.

- SGP41 for VOC and NOx, with the same smoothed "VOC" and fast "VOC Fast" pair as the room units.
- AGS10 metal-oxide TVOC sensor on a second I2C bus at 15 kHz (its limit). It reports absolute ppb,
  so unlike the self-learning SGP41 index it shows how gas builds up over days.
- The BME688 runs as a gas scanner through a local component,
  [`components/bme688_scan`](components/bme688_scan), built on Bosch's open BME68x driver
  instead of the closed BSEC library. Once a minute the heater steps through ten temperatures
  (Bosch profile HP-354, 100 to 320 C), and "Scan" sends the ten resistances as one text value.
  Different gases change different steps, so the scan is a fingerprint that Home Assistant can
  learn odor types from. Package:
  [`common/nu-trash-bme688-scan.yaml`](common/nu-trash-bme688-scan.yaml).
- [`common/nu-trash-bme688.yaml`](common/nu-trash-bme688.yaml) is the BSEC alternative (IAQ
  values, no scan). Bosch's BSEC licence lets you share the yaml but not a compiled binary that
  contains it. [`common/nu-trash-bme680.yaml`](common/nu-trash-bme680.yaml) is for a plain BME680.
- The heater warms the chip about 10 C, so temperature needs the "T-Offset" number and the
  rescaled humidity is approximate.
- AQI texts for each channel and an AQI LED on the board's WS2812, like the NU-AQI units.
- Absolute humidity inside the cabinet as a number, sent on 0.02 g/m³ moves.

---

## Presence

Three kinds of radar, because each is good at something different.

### nu-presence-1, 2

Seeed MR60BHA2 kits (XIAO ESP32-C6, 60 GHz radar, BH1750 light sensor, one RGB LED). Shared logic is
in [`common/mr60-presence-common.yaml`](common/mr60-presence-common.yaml).

- `Occupied` turns on instantly. How it turns off depends on what the target was doing: a person
  walking out clears quickly, and a person who was still gets a longer hold.
- `Max range` fences the radar to its own room when it can see through a wall.
- `Breathing detected` is the strongest sign of a still person, within about 1.5 m.
- Detects a stuck radar and resets it through the module's reset line.
- `Dark` sensor with its own threshold, for light automations.
- Page on port 8080 ([`mr60_web.h`](mr60_web.h)) with live distance, vitals, trends and every setting, with presets and examples.
- Fixes the XIAO's RF switch at boot, which took Wi-Fi from -83 dBm to -39 dBm.

`nu-presence-2` is written but not flashed yet.

### nu-presence-24ghz-1

An HLK-LD2410C on a Waveshare ESP32-S3-LCD-1.47B (it started on an Arduino Nano ESP32). This
radar reports moving and still energy in 0.75 m distance gates, so it can see someone sitting on
a couch.

- The 1.47" screen has three pages: Presence (MOVING / STILL / CLEAR banner, target distance,
  zone chips, move and still energy bars), Gates (per-ring energies against their thresholds) and
  Status. The BOOT button or the `Display page` select switches pages; the screen can turn off
  when the room is clear.
- The board's RGB LED is the presence light: blue while moving, green while still only, with a
  brightness setting, an optional dim glow when clear, and an off switch.

- Per-gate sensitivity, two distance zones and a `Moving target` tuned separately from `Occupied`.
- Tuning page on port 8080 ([`radar_web.h`](radar_web.h)) with live gate energies and a room view.
- The presence LED and the per-gate energies stay on the unit and are not sent to Home Assistant; the
  distances and energies go out every 10 s on larger steps.
  The page opens locked, so a stray tap or scroll on a phone can't drag a threshold; unlock it to
  edit, and it locks again two minutes after the last change.
- `Person present` comes from [`common/human-filter.yaml`](common/human-filter.yaml) and
  [`human_filter.h`](human_filter.h). It learns each ring's normal energy all the time, so anything that
  stays in its ring (a fan, a curtain) fades into the background, and it only calls a person when
  energy stands out from that and travels between rings. It runs next to the radar's own `Occupied`
  and doesn't change its thresholds. Here it learns only while `Occupied` is off, as nothing in the room is a machine.
- The tuning page saves the room layout on the device, so every browser sees the same plan.
- Wiring is at the top of the yaml.

### nu-presence-24ghz-2

An HLK-LD2450 on an Apollo MTR-1. This radar knows where up to three people are, but it has no
breathing detection and no sensitivity setting, so a seated person simply fades out.

[`presence_2450.h`](presence_2450.h) deals with that using one rule: **people don't vanish, to leave
they have to move.**

- A new target only counts once it has travelled half a metre (lock-on). A towel swaying in a vent
  draught or a curtain never gets that far, so it never holds the room. Each one that times out marks
  a still-object spot, and from the second time that spot can't pick up a lost track or trip
  `Moving target` unless a real track is close by. The map shows checking targets as dashed rings
  and still objects as grey crosses.
- A track lost while moving means the person walked out, so it clears after `Clear delay`.
- A track lost while still means they faded out, so it's held for `Still hold`.
- Each person has their own track, so someone leaving doesn't clear someone sitting down.
- Tracks survive a restart or flash. A silent radar reads as an empty room instead of a stuck one.
- **Rest zones** (v1.19, `presence_2450.h` v1.8): a zone can be marked as a couch or bed. Someone
  who goes still within 0.7 m of it gets that zone's `Still hold`, so a nap stays occupied. When
  the hold runs out without anyone walking away, the seat is remembered, and a target seen there
  again counts at once with no lock-on travel. Here the Couch zone is one.
- `Zone 1-3` rectangles or polygons (up to 8 corners), drawn on the page or typed into Home Assistant,
  each with its own `Still hold`. Here: Couch, Floor and Walkway, with a TV Loft activities card
  that sets the holds in one tap.
- Zone entities take their names from the same list as the page. Each zone has a `Track <zone>`
  switch: with one off, people are only tracked in the zones still on, and targets or motion
  elsewhere are ignored. Here `Track Walkway` is off, so walking past the stairs doesn't count.
- Tuning page on port 8080 ([`radar_web_2450.h`](radar_web_2450.h)) with a live top-down room map.
- `Web page`, `Still preset` and `Moving preset` show the page's status and the current presets in Home Assistant.

### nu-masterbath-1

A cheap ESP32-2432S028R touch screen board with a Sensirion SEN54 and an HLK-LD2450 radar, made to
replace a bathroom air quality sensor and add presence. The radar part is the `nu-presence-24ghz-2`
logic, shared through [`common/ld2450-presence.yaml`](common/ld2450-presence.yaml).

- PM, VOC, temperature and humidity with the same level colours as the other air quality units.
  The SEN54 has no CO2 or NOx, so the level is VOC and PM only.
- The board has nothing on the I2C bus but the ESP32's weak internal pull-ups, so the bus runs at
  10 kHz. At 100 kHz the SEN54 didn't answer over a spliced cable.
- Screen in four orientations (`Screen Orientation`), and the back RGB LED shows the air level.
  Screen and LED brightness can follow a Home Assistant light (`Brightness Follows Bath Light`).
- Three zones (main room, toilet corner, closet) with per-zone holds and a Bathroom activities
  card: hands and teeth, shaving, dressing, toilet, nails, shower, tub soak.
- The same lock-on as `nu-presence-24ghz-2`, added for a towel that moved in the vent draught.
- An HVAC tile shows what the heating and ventilation are doing for the room and why (heating, cooling,
  venting for humidity, VOC or PM). It reads one Home Assistant sensor (substitution `hvac_entity`): the state
  is the headline, and the attributes `kind` (heat, cool, free, vent, purge, fan, closed, idle), `sub` and
  `detail` give the tile colour, the second line and the detail lines.
- **One live snapshot** (v0.20): the tiles, the detail page, the level, the LED and the web page all
  read the same values, taken at every 5-second reading. Before, some showed the smoothed copies
  meant for Home Assistant and ran up to 50 seconds behind the tiles. The Home Assistant values are unchanged.
- Tap any tile for a detail page with all of that reading's numbers. Tap again or wait 30 seconds to go
  back. A tap on a dark screen only wakes it.
- Touch sets itself up: the first touch after flashing shows a dot, and one tap on it picks the right touch
  mapping for the panel (kept in flash, right in every Screen Orientation). The "Touch setup" button shows
  the dot again.
- **Radar settings re-read** (v0.16): if the radar does not answer the settings read at power-up, the read is
  repeated until it does, so the zones are never shown empty.
- **Freeze recorder** (v0.16): a "Last stall" sensor keeps when the main loop was blocked, for how long and which
  component was slow; after two minutes of it the unit restarts itself.
- The tuning page on port 8080 has an Air quality and HVAC card with the same readings.
- The VOC delta (10-minute window) and the VOC and PM2.5 3-minute shorts are computed on the device
  with Home Assistant's `statistics` rules.
- Mount the LD2450 upright (long side vertical). Turned 90 degrees, its left and right read as up
  and down.

### nu-garage-1

A garage unit in one printed case: a Sensirion SEN55 for the air and an HLK-LD2410C radar for
presence, on an ESP32-S3 Super Mini. The SEN55 part follows `nu-esp32-s3-1`, the radar part
`nu-presence-24ghz-1` (same [`radar_web.h`](radar_web.h) tuning page).

- PM, VOC, NOx, temperature and humidity, with the same EPA PM AQI and status texts as the other
  air quality units. The SEN55 has no carbon monoxide sensor, so this is not a CO alarm.
- The ESP32 heats the case, so the SEN55 temperature carries a fixed offset measured against a
  separate garage sensor. Sensirion's compensation adjusts humidity with it, so absolute humidity
  and dew point are unaffected.
- `Moving target` holds for 5 seconds, so a walk through the garage is one clean event for lights.
- Engineering mode turns itself on after every boot, so the per-gate energies are always there. They
  stay on the unit (human filter and tuning page) and are not sent to Home Assistant.
- If the radar goes quiet for 10 seconds it gets an end-configuration command, and
  `Radar stall fixes` counts how often that happened. Keep the radar's Bluetooth off: with it on,
  this module stopped sending presence data.
- `Person present` comes from [`common/human-filter.yaml`](common/human-filter.yaml) and
  [`human_filter.h`](human_filter.h). It learns each ring's normal energy all the time, so anything that
  stays in its ring (a 3D printer, a fan) fades into the background, and it only calls a person when
  energy stands out from that and travels between rings. It runs next to the radar's own `Occupied`
  and doesn't change its thresholds. Ring 1 is skipped because the unit sees its own SEN55 fan there. The tuning page shows it.
- The tuning page on port 8080 has an Air quality card: the overall level (the worst of PM AQI, VOC and NOx,
  and which one raised it) with all the SEN55 readings. `radar_web.h` shows it for any device that calls
  `radar_web_aq()`.

---

## Around the house

### nu-range-hood

Replaces the controls on a three-speed kitchen hood.

- Three relays with an interlock, so two speeds can never be on at once.
- The physical speed switches keep working alongside the `Fan Speed` selector in Home Assistant.
- Logs its last four relay moves to a sensor, which is how odd clicking gets diagnosed.

### nu-thread-1

An ESP32-H2 soil moisture sensor on Thread instead of Wi-Fi. It also publishes radio counters such
as retries, CCA failures and partition changes, which is useful for spotting Wi-Fi overlap. The frame
counters go to Home Assistant every 10 minutes.

### nu-wt-1

An ESP32-C6 that runs a small water pump through a relay, exposed as a Home Assistant `valve`.

### nu-test-1

A bench board with an SHT4x and the Nano's RGB LED, used for trying things out.

---

## Using these

The folder layout matches an ESPHome config folder, so headers and `common/` have to stay next to the yaml.

```bash
cp secrets.example.yaml secrets.yaml
```

Fill in `secrets.yaml`, then build a device:

```bash
esphome run nu-aqi-1.yaml
```

Some things to know first:

- **Secrets:** every key and password is a `!secret` reference, listed in
  [`secrets.example.yaml`](secrets.example.yaml). All 22 configs validate on ESPHome 2026.11 with it filled in.
- **Room names:** rooms here are generic (Office 1, Bedroom 2), so they differ slightly from what
  runs in the house. Any `light.` or `sensor.` entity a config reads needs to match your own.
- **Home Assistant:** several devices depend on automations that live in Home Assistant and aren't
  in this repo. The damper controller, for example, only moves when told to.
- **Wi-Fi roaming:** every Wi-Fi device includes
  [`common/wifi-steer.yaml`](common/wifi-steer.yaml). ESPHome's own roaming checks three times
  after a connect and then stops, so a device that joined a far mesh node stays there. This keeps
  checking while the signal is under -60 dBm and moves only to a node at least 10 dB stronger.
- **Wi-Fi power:** [`common/wifi-power.yaml`](common/wifi-power.yaml) + [`wifi_power.h`](wifi_power.h)
  run on every Wi-Fi device. An always-on receiver is what heats the chip (one unit fell from 154 °F to
  115 °F with modem sleep alone), so the radio sleeps between beacons while the link is healthy. The
  unit wakes it by itself on trouble while sleeping (Wi-Fi lost, three Home Assistant API drops in
  30 min, or signal under -72 dBm) and stays awake 2 h, then 4, 8, 16, 24 h on repeats. Transmit power
  follows the smoothed signal (8.5 dBm at -40 dBm, 20 dBm at -60 dBm and weaker). The radio never goes
  above the yaml `output_power`, so every device starts at 20 dB and the code lowers it.
- **Mains and HVAC:** the hood and damper builds switch real loads. Wire them safely and at your own risk.

## Credits

- [hunterjm/ac-infinity-ble](https://github.com/hunterjm/ac-infinity-ble): the AC Infinity Bluetooth protocol
- [MallocArray/airgradient_esphome](https://github.com/MallocArray/airgradient_esphome): AirGradient pins and the EPA formula
- [ApolloAutomation/MTR-1](https://github.com/ApolloAutomation/MTR-1): MTR-1 pin map
- Seeed Studio: the MR60BHA2 kit firmware these started from
- [boschsensortec/BME68x_SensorAPI](https://github.com/boschsensortec/BME68x_SensorAPI) (BSD-3, pulled at build time): the driver under `bme688_scan`

## Licence

MIT. See [LICENSE](LICENSE).
