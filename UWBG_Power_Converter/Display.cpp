#include <Arduino.h>
#include <string.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7796S_kbv.h>
#include <FT6336U.h>
#include "Display.h"
#include "Config.h"
#include "Relays.h"
#include "LoadControl.h"
#include "ChargeController.h"

static Adafruit_ST7796S_kbv tft(LCD_CS_PIN, LCD_RS_PIN, LCD_RST_PIN);
static FT6336U touchCtrl(TOUCH_RST_PIN, TOUCH_INT_PIN);

constexpr uint16_t rgb565(uint8_t red, uint8_t green, uint8_t blue) {
  return ((red & 0xF8) << 8) | ((green & 0xFC) << 3) | (blue >> 3);
}

static constexpr uint16_t COLOR_WHITE = rgb565(255, 255, 255);
static constexpr uint16_t COLOR_RED = rgb565(176, 39, 59);
static constexpr uint16_t COLOR_GREEN = rgb565(18, 97, 74);
static constexpr uint16_t COLOR_WAIT = rgb565(242, 205, 125);
static constexpr uint16_t COLOR_BG = rgb565(247, 244, 237);
static constexpr uint16_t COLOR_TEXT = rgb565(23, 37, 58);
static constexpr uint16_t COLOR_AMBER = rgb565(126, 74, 24);
static constexpr uint16_t COLOR_MEASUREMENT_ACCENT = rgb565(38, 77, 137);
static constexpr uint16_t COLOR_CONTROL_ACCENT = rgb565(19, 90, 102);
static constexpr uint16_t COLOR_BTN_DARK = rgb565(29, 44, 72);
static constexpr uint16_t COLOR_LINE = rgb565(174, 190, 209);
static constexpr uint16_t COLOR_INACTIVE = rgb565(222, 231, 240);
static constexpr uint16_t COLOR_BG_MEASUREMENT = rgb565(236, 244, 252);
static constexpr uint16_t COLOR_BG_CONTROL = rgb565(236, 247, 241);

static constexpr int16_t SCREEN_W = 480;
static constexpr int16_t SCREEN_H = 320;
// A conservative bus speed for the panel's jumper-wire connection.
static constexpr uint32_t PANEL_SPI_HZ = 8000000;

static constexpr int16_t CONTROL_TAB_BAR_H = 50;
static constexpr int16_t CONTROL_CONTENT_Y = CONTROL_TAB_BAR_H;
static constexpr int16_t MEASUREMENT_ROW_H = 45;
static constexpr int16_t MEASUREMENT_TAB_BAR_H = MEASUREMENT_ROW_H * 2;
static constexpr int16_t MEASUREMENT_CONTENT_Y = MEASUREMENT_TAB_BAR_H;
static constexpr int MEASUREMENT_ROW1_COUNT = 3;
static constexpr int MEASUREMENT_ROW2_COUNT = 3;
static int16_t contentY = CONTROL_CONTENT_Y;
static uint16_t screenBg = COLOR_BG;

static const char* const TAB_LABELS[TAB_COUNT] = {
  "Solar", "Wind", "Ext Batt", "Battery", "Loads", "Control", "Temp", "Relays", "Status"
};

static DisplayTab activeTab = TAB_SOLAR;
static DisplayData latest;       // Most recent values, kept so a tab switch can redraw immediately
static bool haveData = false;
static DisplayData frame;
static bool frameHasData;
static char frameFaultReason[96];
static bool frameFaulted;
static bool frameStopped;

// Home, Measurement, and Control have distinct layouts and hit regions.
enum AppScreen { SCREEN_HOME, SCREEN_MEASUREMENT, SCREEN_CONTROL };
static AppScreen currentScreen = SCREEN_HOME;

// Order matters: drawMeasurementTabBar()/handleMeasurementTabTouch() split
// this into row 1 (first MEASUREMENT_ROW1_COUNT) and row 2 (the rest).
static const DisplayTab MEASUREMENT_TABS[] = {
  TAB_SOLAR, TAB_WIND, TAB_EXT_BATTERY, TAB_BATTERY, TAB_LOADS, TAB_TEMP
};

static const DisplayTab CONTROL_TABS[] = { TAB_CONTROL, TAB_RELAYS, TAB_STATUS };
static const int CONTROL_TAB_COUNT = 3;

// Use the driver's opaque glyphs to replace the previous value. Padding
// erases its trailing characters without clearing the entire measurement row.
static void drawValue(int16_t x, int16_t y, float value, uint8_t digits, const char* unit) {
  char text[20];
  snprintf(text, sizeof(text), "%.*f%s", (int)digits, value, unit);
  tft.setTextSize(4);
  tft.setTextColor(COLOR_TEXT, screenBg);
  tft.setCursor(x, y);
  tft.print(text);
  for (size_t i = strlen(text); i < 19; ++i) tft.write(' ');
}

static void drawLabel(int16_t x, int16_t y, const __FlashStringHelper* text) {
  tft.setTextSize(2);
  tft.setTextColor(COLOR_TEXT, screenBg);
  tft.setCursor(x, y);
  tft.print(text);
}

static void drawStatusLine(int16_t y, const char* text, uint16_t color) {
  tft.setTextSize(2);
  tft.setTextColor(color, screenBg);
  tft.setCursor(10, y);
  tft.print(text);
  for (size_t i = strlen(text); i < 38; ++i) tft.write(' ');
}

// UPDATED 2026-11-25: faultReason (ChargeController.cpp/BuckController.cpp)
// now carries the actual reading that tripped it, e.g. "Hard limit:
// battery voltage 58.2V exceeds 55.0V max (I=1.23A)" -- per the user's
// request that the website (and this panel) show what caused the fault,
// not just that one happened. That can run well past this tab's old
// ~38-char/line ceiling at textSize(2) (460px / 12px-per-char -- see the
// TAB_STATUS case below), so the FAULT branch now draws it across up to
// 2 lines instead of 1. Splits at the last space at-or-before the limit
// so words don't break mid-word; a line with no space in range just
// hard-cuts at the limit instead of silently running off-screen.
static const int STATUS_LINE_MAX_CHARS = 38;

static void splitFaultReasonLine(const char* src, char* line1, char* line2, size_t bufSize) {
  size_t len = strlen(src);
  if (len <= (size_t)STATUS_LINE_MAX_CHARS) {
    strncpy(line1, src, bufSize - 1);
    line1[bufSize - 1] = '\0';
    line2[0] = '\0';
    return;
  }

  int breakAt = STATUS_LINE_MAX_CHARS;
  for (int i = STATUS_LINE_MAX_CHARS; i > 0; i--) {
    if (src[i] == ' ') { breakAt = i; break; }
  }

  int n1 = (breakAt < (int)bufSize) ? breakAt : (int)bufSize - 1;
  strncpy(line1, src, n1);
  line1[n1] = '\0';

  const char* rest = src + breakAt;
  while (*rest == ' ') rest++;   // Skip the space itself
  int n2 = (int)strlen(rest);
  if (n2 > STATUS_LINE_MAX_CHARS) n2 = STATUS_LINE_MAX_CHARS;   // Still too long -- hard-cut line 2 too
  if (n2 > (int)bufSize - 1) n2 = (int)bufSize - 1;
  strncpy(line2, rest, n2);
  line2[n2] = '\0';
}

// ---------------------------------------------------------------------------
// BLOCK 20: mode footer
//
// WHAT: A one-line footer at the bottom of every tab showing whether the
//       firmware is in manual test mode or automatic CC/CV mode.
//
// HOW:  MANUAL_PWM_TEST_MODE is a compile-time #define from Config.h, so
//       this never changes while the board is running -- it's drawn once at
//       startup and again whenever a tab switch clears the content area.
//
// WHY:  The Manual's own display guide used to list "operating mode" under
//       what's NOT shown on screen. Someone looking only at the panel
//       (no laptop attached) couldn't tell manual test mode from real
//       automatic charging. This closes that gap.
// ---------------------------------------------------------------------------
static void drawModeFooter() {
  tft.setTextSize(2);
  tft.setTextColor(COLOR_TEXT, screenBg);
  tft.setCursor(10, 300);
  if (MANUAL_PWM_TEST_MODE) {
    tft.print(F("Mode: MANUAL TEST"));
  } else {
    tft.print(F("Mode: AUTOMATIC"));
  }
}

static void requestFrame(bool pageChanged = false);

static void drawCenteredLabel(int16_t x, int16_t y, int16_t w, int16_t h,
                              const char* text, uint8_t size, uint16_t fg, uint16_t bg) {
  int16_t left, top;
  uint16_t textW, textH;
  tft.setTextSize(size);
  tft.getTextBounds(text, 0, 0, &left, &top, &textW, &textH);
  tft.setTextColor(fg, bg);
  tft.setCursor(x + (w - textW) / 2 - left, y + (h - textH) / 2 - top);
  tft.print(text);
}

static void drawTabSegment(int16_t x, int16_t y, int16_t w, int16_t h,
                           const char* label, bool active, bool home = false) {
  const uint16_t accent = currentScreen == SCREEN_MEASUREMENT
      ? COLOR_MEASUREMENT_ACCENT : COLOR_CONTROL_ACCENT;
  const uint16_t bg = active ? accent : home ? COLOR_BTN_DARK : COLOR_INACTIVE;
  const uint16_t fg = active || home ? COLOR_WHITE : COLOR_TEXT;
  tft.fillRect(x, y, w, h, bg);
  tft.drawRect(x, y, w, h, COLOR_LINE);
  if (active) tft.fillRect(x + 1, y + h - 4, w - 2, 3, COLOR_WHITE);
  drawCenteredLabel(x, y, w, h, label, 2, fg, bg);
}

static void drawGroupTabBar() {
  const int16_t w = SCREEN_W / (CONTROL_TAB_COUNT + 1);
  drawTabSegment(0, 0, w, CONTROL_TAB_BAR_H, "Home", false, true);
  for (int i = 0; i < CONTROL_TAB_COUNT; ++i) {
    const DisplayTab tab = CONTROL_TABS[i];
    drawTabSegment((i + 1) * w, 0, w, CONTROL_TAB_BAR_H, TAB_LABELS[tab], tab == activeTab);
  }
}

static void drawMeasurementTabBar() {
  const int16_t firstWidth = SCREEN_W / (MEASUREMENT_ROW1_COUNT + 1);
  const int16_t secondWidth = SCREEN_W / MEASUREMENT_ROW2_COUNT;
  drawTabSegment(0, 0, firstWidth, MEASUREMENT_ROW_H, "Home", false, true);
  for (int i = 0; i < MEASUREMENT_ROW1_COUNT; ++i) {
    const DisplayTab tab = MEASUREMENT_TABS[i];
    drawTabSegment((i + 1) * firstWidth, 0, firstWidth, MEASUREMENT_ROW_H, TAB_LABELS[tab], tab == activeTab);
  }
  for (int i = 0; i < MEASUREMENT_ROW2_COUNT; ++i) {
    const DisplayTab tab = MEASUREMENT_TABS[MEASUREMENT_ROW1_COUNT + i];
    drawTabSegment(i * secondWidth, MEASUREMENT_ROW_H, secondWidth, MEASUREMENT_ROW_H, TAB_LABELS[tab], tab == activeTab);
  }
}

static void showHome() {
  currentScreen = SCREEN_HOME;
  screenBg = COLOR_BG;
  requestFrame(true);
}

static void showTab(DisplayTab tab) {
  if (tab == activeTab) return;
  activeTab = tab;
  requestFrame(true);
}

static void handleMeasurementTabTouch(uint16_t x, uint16_t y) {
  if (y < MEASUREMENT_ROW_H) {
    const int segment = x / (SCREEN_W / (MEASUREMENT_ROW1_COUNT + 1));
    if (segment == 0) showHome();
    else showTab(MEASUREMENT_TABS[segment - 1]);
  } else {
    const int segment = x / (SCREEN_W / MEASUREMENT_ROW2_COUNT);
    showTab(MEASUREMENT_TABS[MEASUREMENT_ROW1_COUNT + segment]);
  }
}

static void handleGroupTabTouch(uint16_t x) {
  const int segment = x / (SCREEN_W / (CONTROL_TAB_COUNT + 1));
  if (segment == 0) showHome();
  else showTab(CONTROL_TABS[segment - 1]);
}

static const int16_t HOME_BTN_W    = 460;
// UPDATED 2026-11-25: buttons now sit edge-to-edge (no 10px gap between
// them) -- Serial diagnostic data from a real touch test showed several
// taps landing in exactly those gaps (dead zones with nothing drawn and
// nothing to hit-test against), reading as "the button didn't respond"
// even though the touch mapping itself was working correctly. Each
// button's own white border (drawRect in drawHomeButton()) still reads
// as a visible seam between adjacent buttons, so this costs no visual
// clarity -- it just removes the gap a touch could silently fall into.
static const int16_t HOME_BTN_H    = 70;
static const int16_t HOME_STOP_Y   = 5;
static const int16_t HOME_START_Y  = HOME_STOP_Y + HOME_BTN_H;
static const int16_t HOME_MEASURE_Y = HOME_START_Y + HOME_BTN_H;
static const int16_t HOME_CONTROL_Y = HOME_MEASURE_Y + HOME_BTN_H;
static const int16_t HOME_STATUS_Y  = HOME_CONTROL_Y + HOME_BTN_H + 10;

static void drawHomeButton(int16_t y, const char* label, uint16_t bg, uint8_t size) {
  tft.fillRect(10, y, HOME_BTN_W, HOME_BTN_H, bg);
  tft.drawRect(10, y, HOME_BTN_W, HOME_BTN_H, COLOR_LINE);
  drawCenteredLabel(10, y, HOME_BTN_W, HOME_BTN_H, label, size, COLOR_WHITE, bg);
}

static void drawHomeStatusLine() {
  const char* text;
  uint16_t color;
  if (frameFaulted) { text = "Status: FAULT"; color = COLOR_RED; }
  else if (frameStopped) { text = "Status: STOPPED"; color = COLOR_AMBER; }
  else { text = "Status: OK"; color = COLOR_GREEN; }

  constexpr int16_t statusW = 192;
  constexpr int16_t statusH = 20;
  constexpr int16_t statusX = (SCREEN_W - statusW) / 2;
  tft.fillRect(statusX, HOME_STATUS_Y, statusW, statusH, COLOR_BG);
  drawCenteredLabel(statusX, HOME_STATUS_Y, statusW, statusH, text, 2, color, COLOR_BG);
}

static void drawHomeScreen() {
  drawHomeButton(HOME_STOP_Y, "STOP", COLOR_RED, 4);
  drawHomeButton(HOME_START_Y, "START", COLOR_GREEN, 4);
  drawHomeButton(HOME_MEASURE_Y, "MEASUREMENT", COLOR_MEASUREMENT_ACCENT, 3);
  drawHomeButton(HOME_CONTROL_Y, "CONTROL", COLOR_CONTROL_ACCENT, 3);
  drawHomeStatusLine();
}

static void handleHomeTouch(uint16_t x, uint16_t y) {
  if (x < 10 || x >= 10 + HOME_BTN_W) {
    return;
  }

  if (y >= HOME_STOP_Y && y < HOME_STOP_Y + HOME_BTN_H) {
    for (int i = 0; i < RELAY_BOOST_OUTPUT; i++) {
      loadControl_setDesired((RelayId)i, false);   // Same "all 8 operator relays" bound used everywhere else in this project
    }
    chargeController_remoteStop();
    requestFrame();
    return;
  }

  if (y >= HOME_START_Y && y < HOME_START_Y + HOME_BTN_H) {
    for (int i = 0; i < RELAY_BOOST_OUTPUT; i++) {
      loadControl_setDesired((RelayId)i, true);
    }
    chargeController_remoteResume();
    requestFrame();
    return;
  }

  if (y >= HOME_MEASURE_Y && y < HOME_MEASURE_Y + HOME_BTN_H) {
    currentScreen = SCREEN_MEASUREMENT;
    activeTab = TAB_SOLAR;
    contentY = MEASUREMENT_CONTENT_Y;   // Measurement's content starts lower -- its tab bar is 2 rows tall
    screenBg = COLOR_BG_MEASUREMENT;
    requestFrame(true);
    return;
  }

  if (y >= HOME_CONTROL_Y && y < HOME_CONTROL_Y + HOME_BTN_H) {
    currentScreen = SCREEN_CONTROL;
    activeTab = TAB_CONTROL;
    contentY = CONTROL_CONTENT_Y;
    screenBg = COLOR_BG_CONTROL;
    requestFrame(true);
    return;
  }
}

// Draws one temperature value or a placeholder if the probe is unavailable.
static void drawTempValue(int16_t x, int16_t y, bool valid, float value) {
  if (valid) {
    drawValue(x, y, value, 1, " C");
    return;
  }
  tft.setTextSize(4);
  tft.setTextColor(COLOR_TEXT, screenBg);
  tft.setCursor(x, y);
  tft.print(F("--                 "));
}

// ---------------------------------------------------------------------------
// BLOCK 28: Relays tab -- button layout, drawing, and touch handling
//
// WHAT: A 4-column x 2-row grid of 8 buttons (top row: Solar, Wind, Ext
//       Battery, Wind Motor -- sources/drive circuits; bottom row: Data
//       Center, EV Charging, LED Lamp, Other -- the 4 loads), one per
//       operator-controllable relay. Tapping a button toggles what the
//       operator wants (loadControl_setDesired()); the button's color
//       reflects what's actually happening right now. RELAY_BOOST_OUTPUT
//       has no button here -- see RELAY_BUTTON_COUNT below.
//
// HOW:  RELAY_BUTTONS below is the single source of truth for where each
//       button is drawn AND where a tap is tested against -- both
//       drawRelayTab() and handleRelayTabTouch() loop over this same
//       table, so the drawn button and its tap zone can never drift apart.
//
// WHY:  Three button colors, not two, because the 4 load relays have a
//       third real state that solar/wind never do:
//         grey   = OFF              (operator hasn't asked for it)
//         green  = ON               (operator asked, and it's energized)
//         yellow = WAITING          (operator asked, but the automatic
//                                    power-available check is holding it
//                                    off -- only possible for the 4 load
//                                    relays; solar/wind have no override,
//                                    so they can only ever be grey or green)
// ---------------------------------------------------------------------------
struct RelayButtonLayout {
  RelayId relay;          // which relay this button controls
  const char* label;      // short text drawn on the button
  int16_t x, y;            // top-left corner, in screen pixels
};

// UPDATED 2026-11-24, at the user's explicit request ("the touch is not
// responding for us... make them bigger"): switched from 4 columns x 2
// rows (108x68 each) to 2 columns x 4 rows (225x44 each) -- roughly
// DOUBLE the tap area per button, and just as importantly, only 2
// buttons per row instead of 4 means far more horizontal gap between
// adjacent targets. A cramped 4-per-row layout with imprecise touch
// hardware is exactly the kind of thing that produces "I tapped Wind
// and it toggled Ext Batt instead" or a tap landing in the gap between
// two buttons and registering as nothing at all -- both read as "the
// touch isn't responding" even though the controller itself is fine.
static const int16_t RELAY_BTN_W = 225;
static const int16_t RELAY_BTN_H = 44;

static const int16_t RELAY_COL_X[2] = { 10, 245 };   // left edge of each of the 2 columns
static const int16_t RELAY_ROW_Y[4] = {
  CONTROL_CONTENT_Y + 46, CONTROL_CONTENT_Y + 94, CONTROL_CONTENT_Y + 142, CONTROL_CONTENT_Y + 190
};   // top edge of each of the 4 rows -- starts below the ALL ON/ALL OFF row (see drawAllButtonsRow())

// WHAT: Deliberately NOT RELAY_COUNT. RELAY_BOOST_OUTPUT is managed
//       automatically by ChargeController (see ChargeController.cpp),
//       not by operator intent via LoadControl, so it has no touch
//       button here -- sizing this off RELAY_COUNT would silently
//       zero-initialize a 9th {RELAY_SOLAR, nullptr, 0, 0} entry and
//       both loops below would draw/hit-test a bogus button at (0,0)
//       with a null label.
static const int RELAY_BUTTON_COUNT = 8;
struct RelayState {
  bool desired;
  bool actual;
};
static RelayState frameRelays[RELAY_BUTTON_COUNT];

static const RelayButtonLayout RELAY_BUTTONS[RELAY_BUTTON_COUNT] = {
  { RELAY_SOLAR,                 "Solar",    RELAY_COL_X[0], RELAY_ROW_Y[0] },
  { RELAY_WIND,                  "Wind",     RELAY_COL_X[1], RELAY_ROW_Y[0] },
  { RELAY_EXT_BATTERY_SOURCE,    "Ext Batt", RELAY_COL_X[0], RELAY_ROW_Y[1] },
  { RELAY_EXT_BATTERY_WINDMOTOR, "Wind Mtr", RELAY_COL_X[1], RELAY_ROW_Y[1] },
  { RELAY_LOAD_DATACENTER,       "Data Ctr", RELAY_COL_X[0], RELAY_ROW_Y[2] },
  { RELAY_LOAD_EV,                "EV Chg",  RELAY_COL_X[1], RELAY_ROW_Y[2] },
  { RELAY_LOAD_LED_LAMP,          "LED Lamp", RELAY_COL_X[0], RELAY_ROW_Y[3] },
  { RELAY_LOAD_OTHER,             "Other",    RELAY_COL_X[1], RELAY_ROW_Y[3] },
};

// Draws one relay button, colored by its current desired/actual combination.
static void drawRelayButton(int16_t x, int16_t y, const char* label, bool desired, bool actual) {
  uint16_t bg;
  const char* stateText;

  if (!desired) {
    bg = COLOR_INACTIVE;
    stateText = "OFF";
  } else if (actual) {
    bg = COLOR_GREEN;          // asked for, and it's really on
    stateText = "ON";
  } else {
    bg = COLOR_WAIT;           // asked for, but the power check is holding it off (load relays only)
    stateText = "WAIT";
  }

  tft.fillRect(x, y, RELAY_BTN_W, RELAY_BTN_H, bg);          // button background
  tft.drawRect(x, y, RELAY_BTN_W, RELAY_BTN_H, COLOR_WHITE); // thin border so it reads as a tappable button
  tft.setTextSize(2);
  tft.setTextColor(desired && actual ? COLOR_WHITE : COLOR_TEXT, bg);
  tft.setCursor(x + 8, y + 6);
  tft.print(label);
  tft.print(F("  "));
  tft.print(stateText);   // Now on the SAME line as the label -- the shorter 44px-tall button no longer has room to stack two lines
}

// ---------------------------------------------------------------------------
// WHAT: ALL ON / ALL OFF -- added 2026-11-24, at the user's explicit
//       request to reduce how many taps it takes to manage everything.
//       Mirrors the website's existing All ON/All OFF buttons, calling
//       the exact same loadControl_setDesired() entry point every
//       individual relay button already uses.
// ---------------------------------------------------------------------------
static const int16_t ALL_BTN_Y = CONTROL_CONTENT_Y + 4;
static const int16_t ALL_BTN_H = 36;
static const int16_t ALL_BTN_W = 225;

static void drawAllButtonsRow() {
  tft.fillRect(RELAY_COL_X[0], ALL_BTN_Y, ALL_BTN_W, ALL_BTN_H, COLOR_GREEN);
  tft.drawRect(RELAY_COL_X[0], ALL_BTN_Y, ALL_BTN_W, ALL_BTN_H, COLOR_WHITE);
  tft.setTextSize(2);
  tft.setTextColor(COLOR_WHITE, COLOR_GREEN);
  tft.setCursor(RELAY_COL_X[0] + 8, ALL_BTN_Y + 10);
  tft.print(F("ALL ON"));

  tft.fillRect(RELAY_COL_X[1], ALL_BTN_Y, ALL_BTN_W, ALL_BTN_H, COLOR_RED);
  tft.drawRect(RELAY_COL_X[1], ALL_BTN_Y, ALL_BTN_W, ALL_BTN_H, COLOR_WHITE);
  tft.setTextColor(COLOR_WHITE, COLOR_RED);
  tft.setCursor(RELAY_COL_X[1] + 8, ALL_BTN_Y + 10);
  tft.print(F("ALL OFF"));
}

// Draws the ALL ON/ALL OFF row plus all 8 relay buttons, reading each
// one's current state from LoadControl.
static void drawRelayTab(bool full) {
  static RelayState drawn[RELAY_BUTTON_COUNT];
  if (full) drawAllButtonsRow();
  for (int i = 0; i < RELAY_BUTTON_COUNT; i++) {
    const RelayButtonLayout& btn = RELAY_BUTTONS[i];
    const RelayState state = frameRelays[i];
    if (full || state.desired != drawn[i].desired || state.actual != drawn[i].actual) {
      drawRelayButton(btn.x, btn.y, btn.label, state.desired, state.actual);
      drawn[i] = state;
    }
  }
}

// Checks a touch point against the ALL ON/ALL OFF buttons, then every
// individual relay button's rectangle; acts on the first match.
static void handleRelayTabTouch(uint16_t x, uint16_t y) {
  if (y >= ALL_BTN_Y && y < ALL_BTN_Y + ALL_BTN_H) {
    bool hitAllOn  = (x >= RELAY_COL_X[0]) && (x < RELAY_COL_X[0] + ALL_BTN_W);
    bool hitAllOff = (x >= RELAY_COL_X[1]) && (x < RELAY_COL_X[1] + ALL_BTN_W);
    if (hitAllOn || hitAllOff) {
      for (int i = 0; i < RELAY_BUTTON_COUNT; i++) {
        loadControl_setDesired(RELAY_BUTTONS[i].relay, hitAllOn);
      }
      requestFrame();
      return;
    }
  }

  for (int i = 0; i < RELAY_BUTTON_COUNT; i++) {
    const RelayButtonLayout& btn = RELAY_BUTTONS[i];
    bool withinX = (x >= btn.x) && (x < btn.x + RELAY_BTN_W);
    bool withinY = (y >= btn.y) && (y < btn.y + RELAY_BTN_H);
    if (withinX && withinY) {
      bool current = loadControl_getDesired(btn.relay);
      loadControl_setDesired(btn.relay, !current);   // flip operator intent
      requestFrame();
      return;
    }
  }
}

// Draws the three power values (V, A, W) for one sensor on a tab.
static void drawPowerTab(const PowerReading& r, bool full) {
  if (full) drawLabel(10, contentY + 10, F("Voltage"));
  drawValue(10, contentY + 30, r.busVoltage_V, 2, " V");

  if (full) drawLabel(10, contentY + 80, F("Current"));
  drawValue(10, contentY + 100, r.current_A, 2, " A");

  if (full) drawLabel(10, contentY + 150, F("Power"));
  drawValue(10, contentY + 170, r.power_W, 2, " W");
}

// ---------------------------------------------------------------------------
// BLOCK 36: Loads tab -- added 2026-11-24, per the user's explicit request
// to bring the touchscreen up to parity with the website/Serial, both of
// which have shown the individual Load1-4 breakdown for a while now.
//
// WHAT: One compact line per load (aggregate total, then each of the 4
//       individually) -- label, then V/A/W all on the same line, same
//       format printStatusReport() already uses in the Serial output, so
//       all three interfaces (touchscreen, Serial, website) read
//       consistently.
// WHY ONE LINE PER LOAD, NOT THE USUAL drawPowerTab() STYLE (large,
//       stacked V/A/W blocks): drawPowerTab()'s large-text layout is
//       built for ONE sensor per tab -- fitting 5 readings (aggregate +
//       4 individual) in that same style would badly overflow the
//       screen. A compact single line per reading, smaller text, is the
//       tradeoff that fits all 5 without a second tab or scrolling.
// ---------------------------------------------------------------------------
static void drawLoadRow(int16_t y, const char* label, const PowerReading& r) {
  char text[39];
  snprintf(text, sizeof(text), "%s%.2fV %.2fA %.2fW",
           label, r.busVoltage_V, r.current_A, r.power_W);
  drawStatusLine(y, text, COLOR_TEXT);
}

static void drawLoadsTab() {
  drawLoadRow(contentY + 10,  "Total:        ", frame.load);
  drawLoadRow(contentY + 44,  "Load1 (DC):   ", frame.load1);
  drawLoadRow(contentY + 78,  "Load2 (EV):   ", frame.load2);
  drawLoadRow(contentY + 112, "Load3 (LED):  ", frame.load3);
  drawLoadRow(contentY + 146, "Load4 (Other):", frame.load4);
}

// ---------------------------------------------------------------------------
// BLOCK 37: Status tab Stop/Resume buttons -- added 2026-11-24, at the
// user's explicit request ("There is not stop and start"). Until now
// these existed only on the laptop website -- the physical panel could
// show charging status but had no way to actually stop/resume it.
//
static const int16_t CHARGE_BTN_W     = 460;
static const int16_t CHARGE_BTN_H     = 50;
static const int16_t CHARGE_STOP_Y    = CONTROL_CONTENT_Y + 125;
static const int16_t CHARGE_RESUME_Y  = CONTROL_CONTENT_Y + 183;

static void drawChargeButtons() {
  const bool faulted = frameFaulted;
  const bool stopped = frameStopped;

  bool stopActive = !faulted && !stopped;     // Only clickable while actually running
  uint16_t stopBg = stopActive ? COLOR_RED : COLOR_INACTIVE;
  tft.fillRect(10, CHARGE_STOP_Y, CHARGE_BTN_W, CHARGE_BTN_H, stopBg);
  tft.drawRect(10, CHARGE_STOP_Y, CHARGE_BTN_W, CHARGE_BTN_H, COLOR_WHITE);
  drawCenteredLabel(10, CHARGE_STOP_Y, CHARGE_BTN_W, CHARGE_BTN_H,
                    "STOP", 3, stopActive ? COLOR_WHITE : COLOR_TEXT, stopBg);

  bool resumeActive = !faulted && stopped;    // Only clickable while actually stopped
  uint16_t resumeBg = resumeActive ? COLOR_GREEN : COLOR_INACTIVE;
  tft.fillRect(10, CHARGE_RESUME_Y, CHARGE_BTN_W, CHARGE_BTN_H, resumeBg);
  tft.drawRect(10, CHARGE_RESUME_Y, CHARGE_BTN_W, CHARGE_BTN_H, COLOR_WHITE);
  drawCenteredLabel(10, CHARGE_RESUME_Y, CHARGE_BTN_W, CHARGE_BTN_H,
                    "RESUME", 3, resumeActive ? COLOR_WHITE : COLOR_TEXT, resumeBg);
}

// Checks a touch point against the Stop/Resume buttons; acts only if the
// tapped button is actually active right now (matches its drawn color --
// tapping a greyed-out button does nothing, same spirit as every other
// disabled control in this project).
static void handleStatusTabTouch(uint16_t x, uint16_t y) {
  if (x < 10 || x >= 10 + CHARGE_BTN_W) {
    return;
  }

  if (y >= CHARGE_STOP_Y && y < CHARGE_STOP_Y + CHARGE_BTN_H) {
    if (!chargeController_isFaulted() && !chargeController_isRemoteStopped()) {
      chargeController_remoteStop();
      requestFrame();
    }
    return;
  }

  if (y >= CHARGE_RESUME_Y && y < CHARGE_RESUME_Y + CHARGE_BTN_H) {
    if (!chargeController_isFaulted() && chargeController_isRemoteStopped()) {
      chargeController_remoteResume();
      requestFrame();
    }
    return;
  }
}

static void drawActiveTabValues(bool full) {
  if (!frameHasData && activeTab != TAB_RELAYS && activeTab != TAB_STATUS) return;

  switch (activeTab) {
    case TAB_SOLAR:
      drawPowerTab(frame.solar, full);
      break;
    case TAB_WIND:
      drawPowerTab(frame.wind, full);
      break;
    case TAB_EXT_BATTERY:
      drawPowerTab(frame.extBattery, full);
      break;
    case TAB_BATTERY:
      drawPowerTab(frame.battery, full);
      break;
    case TAB_LOADS:
      drawLoadsTab();
      break;
    case TAB_CONTROL:
      if (full) drawLabel(10, contentY + 10, F("Boost Duty Cycle"));
      drawValue(10, contentY + 30, frame.dutyPercent, 1, " %");

      // Added 2026-11-24: Buck Duty Cycle was missing from the touchscreen
      // entirely -- the website and Serial Monitor have shown both duty
      // cycles for a while now, this brings the touchscreen to parity.
      if (full) drawLabel(10, contentY + 80, F("Buck Duty Cycle"));
      drawValue(10, contentY + 100, frame.buckDutyPercent, 1, " %");

      if (full) drawLabel(10, contentY + 150, F("Efficiency"));
      drawValue(10, contentY + 170, frame.efficiencyPercent, 1, " %");
      break;
    case TAB_TEMP:
      if (full) drawLabel(10, contentY + 10, F("Boost GaN Switch"));
      drawTempValue(10, contentY + 30, frame.temps.valid, frame.temps.boostGanSwitchTemp_C);

      if (full) drawLabel(10, contentY + 80, F("Buck GaN Switch"));
      drawTempValue(10, contentY + 100, frame.temps.valid, frame.temps.buckGanSwitchTemp_C);
      break;
    case TAB_RELAYS:
      drawRelayTab(full);
      break;
    case TAB_STATUS:
      if (full) drawLabel(10, contentY + 10, F("Charge controller"));
      if (frameFaulted) {
        tft.setTextSize(3);
        tft.setTextColor(COLOR_RED, screenBg);
        tft.setCursor(10, contentY + 30);
        tft.print(F("FAULT  "));
        // faultReason can now run past one line's ~38-char ceiling (it
        // carries the actual reading that tripped it -- see
        // splitFaultReasonLine()'s comment), so this gets 2 lines; the
        // gaps around it were tightened (16px/9px -> 2px) to make room
        // without pushing the Stop/Resume buttons below down.
        char line1[40], line2[40];
        splitFaultReasonLine(frameFaultReason, line1, line2, sizeof(line1));
        drawStatusLine(contentY + 56, line1, COLOR_TEXT);
        drawStatusLine(contentY + 74, line2, COLOR_TEXT);
        drawStatusLine(contentY + 96, "Reset board or use laptop dashboard.", COLOR_TEXT);
      } else if (frameStopped) {
        // Deliberate operator pause from the web dashboard -- distinct from
        // FAULT (different color, different message, and critically:
        // resumable from the dashboard, not "reset the board").
        tft.setTextSize(3);
        tft.setTextColor(COLOR_AMBER, screenBg);
        tft.setCursor(10, contentY + 30);
        tft.print(F("STOPPED"));
        drawStatusLine(contentY + 56, "Charging paused by operator.", COLOR_TEXT);
        drawStatusLine(contentY + 74, "", COLOR_TEXT);
        drawStatusLine(contentY + 96, "Resume below or from laptop.", COLOR_TEXT);
      } else {
        tft.setTextSize(3);
        tft.setTextColor(COLOR_GREEN, screenBg);
        tft.setCursor(10, contentY + 30);
        tft.print(F("OK     "));
        drawStatusLine(contentY + 56, "", COLOR_TEXT);
        drawStatusLine(contentY + 74, "", COLOR_TEXT);
        drawStatusLine(contentY + 96, "Running normally.", COLOR_TEXT);
      }
      drawChargeButtons();   // Added 2026-11-24 -- see BLOCK 37 above
      break;
    default:
      break;
  }
}

static bool frameRequested = false;
static bool pageTransition = false;

static void requestFrame(bool pageChanged) {
  frameRequested = true;
  pageTransition |= pageChanged;
}

static void beginFrame() {
  frame = latest;
  frameHasData = haveData;
  frameFaulted = chargeController_isFaulted();
  frameStopped = chargeController_isRemoteStopped();
  snprintf(frameFaultReason, sizeof(frameFaultReason), "%s",
           frameFaulted ? chargeController_getFaultReason() : "");
  if (currentScreen == SCREEN_CONTROL && activeTab == TAB_RELAYS) {
    for (int i = 0; i < RELAY_BUTTON_COUNT; ++i) {
      const RelayId relay = RELAY_BUTTONS[i].relay;
      frameRelays[i] = {loadControl_getDesired(relay), loadControl_getActual(relay)};
    }
  }
}

void display_renderStep() {
  if (!frameRequested) return;

  const bool wasFaulted = frameFaulted;
  const bool wasStopped = frameStopped;
  char oldReason[sizeof(frameFaultReason)];
  memcpy(oldReason, frameFaultReason, sizeof(oldReason));
  beginFrame();
  const bool full = pageTransition;
  const bool stateChanged = wasFaulted != frameFaulted || wasStopped != frameStopped ||
                            strcmp(oldReason, frameFaultReason) != 0;
  frameRequested = false;
  pageTransition = false;

  if (currentScreen == SCREEN_HOME) {
    if (full) {
      tft.fillScreen(screenBg);
      drawHomeScreen();
    } else if (stateChanged) {
      drawHomeStatusLine();
    }
  } else {
    if (full) {
      if (currentScreen == SCREEN_MEASUREMENT) drawMeasurementTabBar();
      else drawGroupTabBar();
      tft.fillRect(0, contentY, SCREEN_W, SCREEN_H - contentY, screenBg);
      drawModeFooter();
    }
    if (full || activeTab != TAB_STATUS || stateChanged) drawActiveTabValues(full);
  }
}

void display_init() {
  pinMode(LCD_LED_PIN, OUTPUT);
  digitalWrite(LCD_LED_PIN, HIGH);
  tft.begin(PANEL_SPI_HZ);
  // Keep the installed driver's RGB565 setup and landscape color order.
  tft.setRotation(3);
  tft.setTextWrap(false);
  requestFrame(true);
  display_renderStep();
  Serial.println(F("Display: ST7796 direct drawing at 8 MHz"));
  touchCtrl.begin();
  Wire.beginTransmission(I2C_ADDR_FT6336U);
  Wire.write(FT6336U_ADDR_THRESHOLD);
  Wire.write((uint8_t)TOUCH_SENSITIVITY_THRESHOLD);
  if (Wire.endTransmission() != 0) {
    Serial.println(F("Touch controller did not acknowledge its setup."));
  }
}

void display_update(const DisplayData& data) {
  const bool firstData = !haveData;
  latest = data;
  haveData = true;
  requestFrame(firstData && currentScreen != SCREEN_HOME);
}

static bool readTouchFrame(uint8_t (&report)[5]) {
  // TD_STATUS followed by P1_XH, P1_XL, P1_YH, P1_YL. Take one
  // coherent sample with no per-register waits or retry loops.
  Wire.beginTransmission(I2C_ADDR_FT6336U);
  Wire.write(FT6336U_ADDR_TD_STATUS);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)I2C_ADDR_FT6336U, sizeof(report)) != sizeof(report)) return false;
  for (uint8_t& byte : report) byte = (uint8_t)Wire.read();
  return true;
}

void display_handleTouch() {
  static uint8_t releaseSamples = 0;
  uint8_t report[5];
  if (!readTouchFrame(report)) return;  // A bus error cannot re-arm a held touch.

  const uint8_t count = report[0] & 0x0F;
  if (count == 0) {
    if (releaseSamples < 2) ++releaseSamples;
    return;
  }

  const bool freshPress = releaseSamples == 2;
  releaseSamples = 0;
  const uint8_t event = report[1] >> 6;
  if (!freshPress || count != 1 || (event != 0 && event != 2) || pageTransition) return;

  const uint16_t rawX = ((report[1] & 0x0F) << 8) | report[2];
  const uint16_t rawY = ((report[3] & 0x0F) << 8) | report[4];
  if (rawX >= SCREEN_H || rawY >= SCREEN_W) return;
  const uint16_t x = SCREEN_W - 1 - rawY;
  const uint16_t y = rawX;

  if (currentScreen == SCREEN_HOME) {
    handleHomeTouch(x, y);
  } else if (currentScreen == SCREEN_MEASUREMENT) {
    if (y < MEASUREMENT_TAB_BAR_H) handleMeasurementTabTouch(x, y);
  } else if (y < CONTROL_TAB_BAR_H) {
    handleGroupTabTouch(x);
  } else if (activeTab == TAB_RELAYS) {
    handleRelayTabTouch(x, y);
  } else if (activeTab == TAB_STATUS) {
    handleStatusTabTouch(x, y);
  }
}
