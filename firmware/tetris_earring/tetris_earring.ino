/*
 * Tetris earring firmware - ATtiny816 (8 KB flash / 512 B RAM) or ATtiny1616, megaTinyCore, SerialUPDI.
 *
 * Board settings (Tools menu / arduino-cli FQBN options), then "Burn Bootloader" once to set the fuses:
 *   Clock 10 MHz internal, BOD 2.6V, BOD mode Sampled/Disabled (125 Hz), EEPROM retained
 *   ATtiny816 : megaTinyCore:megaavr:atxy6:chip=816,clock=10internal,bodvoltage=2v6,bodmode=sampdisslow,eesave=enable
 *   ATtiny1616: megaTinyCore:megaavr:atxy6:chip=1616,clock=10internal,bodvoltage=2v6,bodmode=sampdisslow,eesave=enable
 *
 * Hardware: ATtiny816/1616 + 1 decoupling capacitor + slide switch + 60 SK6805-EC14 LED (JLCPCB Economic PCBA part, GRB, one wire). The LEDs are powered straight from the
 *           battery through the slide switch; PA5 drives D1 DIN directly (serpentine chain, D1 top-left seen from
 *           the front). PA4 and all other pins are unused (input buffers disabled). No button: OFF = everything
 *           dead, ON = the board boots. Use a LiPo WITH a PCM protection board (it is what finally cuts the cell).
 * Each power-up starts the next animation (index kept in EEPROM); mode 0 = auto-played Tetris, the main one.
 * Below 3.5V (under load): two dim red blinks, then an all-black frame (LEDs off, only their ~0.3mA/LED quiescent current is
 * left, which the PCM cuts), PA5 low, ADC off, MCU in power-down for good until the switch is cycled.
 */
#include <tinyNeoPixel_Static.h>
#include <EEPROM.h>
#include <avr/sleep.h>

// ---------------------------------------------------------------- board size and LED budget
#ifndef COLS
#define COLS 6                // 6 for the 6x10 board, 10 for the 10x20 board
#endif
#ifndef ROWS
#define ROWS 10               // 10 or 20
#endif
// LED drive budget on top of the ~0.35mA/LED idle draw: idle + budget <= 1C, the max continuous discharge of
// these small cells. BAT_MAH = the cell of the board (6x10: 40 single / 35 double, 10x20: 200 / 120 mAh);
// the default is the smaller one, safe on both.
#ifndef BAT_MAH
#define BAT_MAH (COLS * ROWS >= 200 ? 120 : 35)
#endif
#define LED_IDLE_MA (COLS * ROWS * 7 / 20)
#define LED_FREE_MA (BAT_MAH - LED_IDLE_MA)
#ifndef MAX_MA
#define MAX_MA (LED_FREE_MA > 100 ? 100 : LED_FREE_MA < 10 ? 10 : LED_FREE_MA)
#endif
#ifndef BRIGHTNESS
#define BRIGHTNESS 16         // 0..255 before the current limiter (was 48: too bright worn)
#endif
#define MA_PER_CHANNEL 5      // SK6805-EC14 channel current at 255 (constant current, datasheet 5 mA)
#define VBAT_CUTOFF_MV 3500   // under load; SK6805-EC14 datasheet min is 3.7V but it runs fine down to ~3.4V, 3.7V would waste ~half the LiPo
#define NUM_LEDS (COLS * ROWS)
#define NUM_MODES 2           // 0 = Tetris, 1 = sparkle (rainbow and rain removed)

#define PIN_DATA PIN_PA5

uint8_t pixels[NUM_LEDS * 3];
// SK6805-EC14 colour order: GRB (datasheet). Timing at 10 MHz (tinyNeoPixel 10 MHz loop, AVRxt cycle counts: ST 1, RCALL 2,
// RET 4): T0H 3 clk = 0.3 us (datasheet 0.2-0.4), T1H 8 clk = 0.8 us (>= 0.7), bit 1.3 us, reset >= 200 us.
tinyNeoPixel leds = tinyNeoPixel(NUM_LEDS, PIN_DATA, NEO_GRB, pixels);

// chain index of the LED at column x (0 = left, front view), row y (0 = top)
static uint16_t idx(uint8_t x, uint8_t y) {
  return (uint16_t)y * COLS + ((y & 1) ? (COLS - 1 - x) : x);
}

static void setXY(uint8_t x, uint8_t y, uint8_t r, uint8_t g, uint8_t b) {
  leds.setPixelColor(idx(x, y), r, g, b);
}

static void clearAll() { memset(pixels, 0, sizeof(pixels)); }

// scale the frame so the LEDs never draw more than MAX_MA, then send it
static void showLimited() {
  uint32_t sum = 0;
  for (uint16_t i = 0; i < sizeof(pixels); i++) sum += pixels[i];
  uint32_t ma255 = sum * MA_PER_CHANNEL;
  if (ma255 > (uint32_t)MAX_MA * 255) {
    uint16_t k = (uint32_t)MAX_MA * 255 * 256 / ma255;
    for (uint16_t i = 0; i < sizeof(pixels); i++) pixels[i] = ((uint16_t)pixels[i] * k) >> 8;
  }
  leds.show();
}

// ---------------------------------------------------------------- power
static uint16_t readVddMv() {
  ADC0.CTRLA |= ADC_ENABLE_bm;       // switched off for sleep; analogRead() returns an error code while off
  analogReference(VDD);
  VREF.CTRLA = (VREF.CTRLA & ~VREF_ADC0REFSEL_gm) | VREF_ADC0REFSEL_1V5_gc;
  delayMicroseconds(100);
  analogRead(ADC_INTREF);
  uint32_t acc = 0;
  for (uint8_t i = 0; i < 8; i++) acc += analogRead(ADC_INTREF);
  if (acc == 0) return 0;
  return (uint32_t)1500 * 1023 * 8 / acc;
}

static void lowPowerPins() {
  for (uint8_t i = 0; i < 8; i++) {
    (&PORTA.PIN0CTRL)[i] = PORT_ISC_INPUT_DISABLE_gc;
    (&PORTB.PIN0CTRL)[i] = PORT_ISC_INPUT_DISABLE_gc;
    (&PORTC.PIN0CTRL)[i] = PORT_ISC_INPUT_DISABLE_gc;
  }
}

static void lowBatteryBlink() {
  for (uint8_t i = 0; i < 2; i++) {          // two dim red blinks
    clearAll();
    setXY(0, 0, 40, 0, 0);
    leds.show();
    delay(250);
    clearAll();
    leds.show();
    delay(250);
  }
}

// final shutdown: black frame, DIN low, ADC off, no wake-up source (interrupts disabled) until the switch is cycled
static void powerOff() {
  clearAll();
  leds.show();
  digitalWrite(PIN_DATA, LOW);
  ADC0.CTRLA &= ~ADC_ENABLE_bm;
  set_sleep_mode(SLEEP_MODE_PWR_DOWN);
  cli();
  sleep_enable();
  for (;;) sleep_cpu();
}

// ---------------------------------------------------------------- colors
static const uint8_t PIECE_RGB[8][3] PROGMEM = {
  {0, 0, 0}, {0, 200, 220}, {230, 200, 0}, {160, 0, 220}, {0, 210, 0},
  {230, 0, 0}, {0, 40, 230}, {240, 100, 0},
};

static void wheel(uint8_t p, uint8_t &r, uint8_t &g, uint8_t &b) {
  if (p < 85) { r = 255 - p * 3; g = p * 3; b = 0; }
  else if (p < 170) { p -= 85; r = 0; g = 255 - p * 3; b = p * 3; }
  else { p -= 170; r = p * 3; g = 0; b = 255 - p * 3; }
}

static uint8_t dim(uint8_t v) { return ((uint16_t)v * BRIGHTNESS) >> 8; }
#ifndef TETRIS_BRIGHTNESS
#define TETRIS_BRIGHTNESS 6   // Tetris lights many LEDs in saturated colours: dimmer than the sparkle
#endif
static uint8_t tdim(uint8_t v) { return ((uint16_t)v * TETRIS_BRIGHTNESS) >> 8; }

// ---------------------------------------------------------------- Tetris (auto-play)
// 7 pieces x 4 rotations, 4x4 masks, bit 15 = top-left cell
static const uint16_t SHAPES[7][4] PROGMEM = {
  {0x0F00, 0x2222, 0x00F0, 0x4444},   // I
  {0x6600, 0x6600, 0x6600, 0x6600},   // O
  {0x4E00, 0x4640, 0x0E40, 0x4C40},   // T
  {0x6C00, 0x4620, 0x06C0, 0x8C40},   // S
  {0xC600, 0x2640, 0x0C60, 0x4C80},   // Z
  {0x8E00, 0x6440, 0x0E20, 0x44C0},   // J
  {0x2E00, 0x4460, 0x0E80, 0xC440},   // L
};

// one animation runs per power-up: its buffers share the same RAM (saves ~70 B of the ATtiny816's 512 B for the stack)
static union {
  uint8_t grid[ROWS][COLS];           // Tetris: 0 empty, 1..7 piece colour
  uint8_t spark[NUM_LEDS];            // Sparkle
  struct { int8_t drop[COLS]; uint8_t hue[COLS]; } rain;  // Rain
} M;
#define grid M.grid
#define spark M.spark
#define drop M.rain.drop
#define dropHue M.rain.hue
static uint8_t curP, curR, tgtR;
static int8_t curX, curY, tgtX;

static uint16_t shape(uint8_t p, uint8_t r) { return pgm_read_word(&SHAPES[p][r & 3]); }

static bool cellOn(uint16_t m, uint8_t i, uint8_t j) { return (m >> (15 - (i * 4 + j))) & 1; }

// occupancy as bit rows, for the placement search
static bool fitsBits(const uint16_t *rows, uint16_t m, int8_t x, int8_t y) {
  for (uint8_t i = 0; i < 4; i++)
    for (uint8_t j = 0; j < 4; j++) {
      if (!cellOn(m, i, j)) continue;
      int8_t cx = x + j, cy = y + i;
      if (cx < 0 || cx >= COLS || cy >= ROWS) return false;
      if (cy >= 0 && (rows[cy] >> cx) & 1) return false;
    }
  return true;
}

static void gridBits(uint16_t *rows) {
  for (uint8_t y = 0; y < ROWS; y++) {
    rows[y] = 0;
    for (uint8_t x = 0; x < COLS; x++)
      if (grid[y][x]) rows[y] |= 1 << x;
  }
}

static bool fitsGrid(uint8_t p, uint8_t r, int8_t x, int8_t y) {
  uint16_t rows[ROWS];
  gridBits(rows);
  return fitsBits(rows, shape(p, r), x, y);
}

// pick the rotation / column a simple heuristic likes best (height, holes, bumpiness, lines)
static void choosePlacement() {
  uint16_t base[ROWS], t[ROWS];
  gridBits(base);
  int32_t best = -2147483647L;
  tgtR = curR;
  tgtX = curX;
  const uint16_t full = (1u << COLS) - 1;
  for (uint8_t r = 0; r < 4; r++) {
    uint16_t m = shape(curP, r);
    for (int8_t x = -2; x < COLS; x++) {
      if (!fitsBits(base, m, x, -2)) continue;
      int8_t y = -2;
      while (fitsBits(base, m, x, y + 1)) y++;
      memcpy(t, base, sizeof(t));
      bool above = false;
      for (uint8_t i = 0; i < 4; i++)
        for (uint8_t j = 0; j < 4; j++)
          if (cellOn(m, i, j)) {
            if (y + i < 0) above = true;
            else t[y + i] |= 1 << (x + j);
          }
      if (above) continue;
      int16_t lines = 0, holes = 0, agg = 0, bump = 0, prevH = -1;
      for (uint8_t yy = 0; yy < ROWS; yy++) if (t[yy] == full) lines++;
      for (uint8_t c = 0; c < COLS; c++) {
        int16_t h = 0;
        bool seen = false;
        for (uint8_t yy = 0; yy < ROWS; yy++) {
          bool on = ((t[yy] >> c) & 1) && t[yy] != full;
          if (on && !seen) { seen = true; h = ROWS - yy; }
          else if (!on && seen && t[yy] != full) holes++;
        }
        agg += h;
        if (prevH >= 0) bump += abs(h - prevH);
        prevH = h;
      }
      int32_t score = -51L * agg + 76L * lines * 10 - 36L * holes * 10 - 18L * bump + random(20);
      if (score > best) { best = score; tgtR = r; tgtX = x; }
    }
  }
}

static bool spawn() {
  curP = random(7);
  curR = 0;
  curX = COLS / 2 - 2;
  curY = -1;
  if (!fitsGrid(curP, curR, curX, curY)) return false;
  choosePlacement();
  return true;
}

static void drawTetris(bool withPiece) {
  clearAll();
  for (uint8_t y = 0; y < ROWS; y++)
    for (uint8_t x = 0; x < COLS; x++) {
      uint8_t c = grid[y][x];
      if (c) setXY(x, y, tdim(pgm_read_byte(&PIECE_RGB[c][0])), tdim(pgm_read_byte(&PIECE_RGB[c][1])),
                   tdim(pgm_read_byte(&PIECE_RGB[c][2])));
    }
  if (withPiece) {
    uint16_t m = shape(curP, curR);
    for (uint8_t i = 0; i < 4; i++)
      for (uint8_t j = 0; j < 4; j++) {
        int8_t x = curX + j, y = curY + i;
        if (cellOn(m, i, j) && y >= 0 && x >= 0 && x < COLS)
          setXY(x, y, tdim(pgm_read_byte(&PIECE_RGB[curP + 1][0])), tdim(pgm_read_byte(&PIECE_RGB[curP + 1][1])),
                tdim(pgm_read_byte(&PIECE_RGB[curP + 1][2])));
      }
  }
  showLimited();
}

static void clearLines() {
  uint8_t full[ROWS];
  uint8_t n = 0;
  for (uint8_t y = 0; y < ROWS; y++) {
    full[y] = 1;
    for (uint8_t x = 0; x < COLS; x++) if (!grid[y][x]) full[y] = 0;
    n += full[y];
  }
  if (!n) return;
  for (uint8_t k = 0; k < 3; k++) {             // flash the full lines
    drawTetris(false);
    for (uint8_t y = 0; y < ROWS; y++)
      if (full[y]) for (uint8_t x = 0; x < COLS; x++) setXY(x, y, (k & 1) ? 0 : tdim(255), (k & 1) ? 0 : tdim(255), (k & 1) ? 0 : tdim(255));
    showLimited();
    delay(90);
  }
  int8_t dst = ROWS - 1;
  for (int8_t y = ROWS - 1; y >= 0; y--)
    if (!full[y]) {
      if (dst != y) memcpy(grid[dst], grid[y], COLS);
      dst--;
    }
  for (; dst >= 0; dst--) memset(grid[dst], 0, COLS);
}

static void gameOver() {
  for (int8_t y = 0; y < ROWS; y++) {           // wipe from the top
    memset(grid[y], 0, COLS);
    drawTetris(false);
    delay(40);
  }
  delay(300);
}

static uint32_t nextStep = 0;
static void tetrisStep() {
  if (millis() < nextStep) return;
  nextStep = millis() + (ROWS > 10 ? 70 : 110);
  bool moved = true;
  if (curR != tgtR && fitsGrid(curP, tgtR, curX, curY)) curR = tgtR;
  else if (curX < tgtX && fitsGrid(curP, curR, curX + 1, curY)) curX++;
  else if (curX > tgtX && fitsGrid(curP, curR, curX - 1, curY)) curX--;
  else moved = false;
  if (moved && curY < 1) {
    // still lining up at the top of the well
  } else if (fitsGrid(curP, curR, curX, curY + 1)) {
    curY++;
  } else {
    uint16_t m = shape(curP, curR);
    for (uint8_t i = 0; i < 4; i++)
      for (uint8_t j = 0; j < 4; j++)
        if (cellOn(m, i, j) && curY + i >= 0) grid[curY + i][curX + j] = curP + 1;
    clearLines();
    if (!spawn()) {
      gameOver();
      spawn();
    }
  }
  drawTetris(true);
}

// ---------------------------------------------------------------- other animations
static uint8_t phase = 0;

static void rainbowStep() {
  for (uint8_t y = 0; y < ROWS; y++)
    for (uint8_t x = 0; x < COLS; x++) {
      uint8_t r, g, b;
      wheel(phase + (x + y) * 12, r, g, b);
      setXY(x, y, dim(r), dim(g), dim(b));
    }
  showLimited();
  phase += 2;
  delay(30);
}

static void rainStep() {
  clearAll();
  for (uint8_t x = 0; x < COLS; x++) {
    if (drop[x] < 0 && random(12) == 0) { drop[x] = 0; dropHue[x] = phase + random(64); }
    if (drop[x] >= 0) {
      uint8_t r, g, b;
      wheel(dropHue[x], r, g, b);
      for (uint8_t t = 0; t < 4; t++) {
        int8_t y = drop[x] - t;
        if (y >= 0 && y < ROWS) setXY(x, y, dim(r) >> t, dim(g) >> t, dim(b) >> t);
      }
      if (++drop[x] > ROWS + 4) drop[x] = -1;
    }
  }
  showLimited();
  phase++;
  delay(ROWS > 10 ? 45 : 70);
}

static void sparkleStep() {
  if (random(3) == 0) spark[random(NUM_LEDS)] = 255;
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    uint8_t r, g, b;
    wheel(phase + i * 7, r, g, b);
    uint8_t v = spark[i];
    leds.setPixelColor(i, ((uint16_t)dim(r) * v) >> 8, ((uint16_t)dim(g) * v) >> 8, ((uint16_t)dim(b) * v) >> 8);
    spark[i] = v > 12 ? v - 12 : 0;
  }
  showLimited();
  phase++;
  delay(25);
}

// ---------------------------------------------------------------- main
static uint8_t mode;
static uint8_t lowCount = 0;
static uint32_t lastBatCheck = 0;

static void startMode() {
  clearAll();
  phase = 0;
  memset(&M, 0, sizeof(M));
  if (mode == 2) memset(drop, -1, sizeof(drop));
  spawn();
  nextStep = 0;
}

static void runMode() {
  switch (mode) {
    case 0: tetrisStep(); break;


    default: sparkleStep(); break;
  }
}

static void checkBattery() {
  if (millis() - lastBatCheck < 2000) return;
  lastBatCheck = millis();
  if (readVddMv() >= VBAT_CUTOFF_MV) {
    lowCount = 0;
  } else if (++lowCount >= 3) {
    lowBatteryBlink();
    powerOff();
  }
}

void setup() {
  lowPowerPins();
  pinMode(PIN_DATA, OUTPUT);
  digitalWrite(PIN_DATA, LOW);
  clearAll();
  leds.show();                               // LEDs are powered at boot: start from a known black frame

  uint16_t v = readVddMv();
  if (v < VBAT_CUTOFF_MV) {                  // flat battery: blink, stay off until the switch is cycled
    lowBatteryBlink();
    powerOff();
  }
  mode = (EEPROM.read(0) + 1) % NUM_MODES;   // next animation at each power-up
  EEPROM.update(0, mode);
  randomSeed(((uint32_t)EEPROM.read(1) << 8) ^ v ^ (uint16_t)SIGROW.TEMPSENSE0);
  EEPROM.update(1, EEPROM.read(1) + 1);

  lastBatCheck = millis();
  startMode();
}

void loop() {
  runMode();
  checkBattery();
}
