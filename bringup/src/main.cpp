// Tab5 + compact sensor backpack bring-up test.
//
// Proves the chain: Tab5 EXT5V_EN -> M5-Bus 5 V -> backpack LDO -> STEMMA QT ports on G3/G4,
// using an Adafruit BMP390 (0x77) as the test sensor. Everything shown on screen is also printed
// to USB serial as one parse-friendly line per event (see tools/monitor.py).
//
// Serial lines:
//   BOOT fw=<ver> board=<id> chiprev=<n>
//   LINES before|after SDA=<0|1> SCL=<0|1>      idle level of G3/G4 (1 = pull-ups powered)
//   EXT5V ON
//   SCAN EXT|INT <addr> <addr> ... | none
//   BMP FOUND addr=0x77 id=0x60 name=BMP390
//   BMP NOTFOUND reason=<text>
//   BMP T=<C> P=<Pa> ALT=<m> n=<reads> err=<errors>
//   BMP LOST
#include <Arduino.h>
#include <M5Unified.h>
#include <Wire.h>
#include <Adafruit_BMP3XX.h>
#include <esp_chip_info.h>
#include <math.h>

static const char* FW_VERSION = "0.1.0";

// Backpack bus (compact board, factory jumpers JP2/JP3 = EXT): M5-Bus pins 19/20.
static const int PIN_EXT_SDA = 3, PIN_EXT_SCL = 4;
static const uint32_t EXT_FREQ = 100000;
static const float SEA_LEVEL_HPA = 1013.25f;

static const uint32_t SCAN_EXT_MS = 2000;     // rescan while no sensor: picks up hot-plugging
static const uint32_t SCAN_INT_MS = 10000;
static const uint32_t READ_MS = 500;
static const int LOST_AFTER_ERRORS = 3;

static Adafruit_BMP3XX bmp;
static M5Canvas canvas(&M5.Display);

enum class State { Searching, NotFound, Found, Lost };
static State state = State::Searching;
static char stateDetail[96] = "starting";
static uint8_t bmpAddr, bmpId;
static const char* bmpName = "";

static bool extFound[128], intFound[128];
static int extCount = -1, intCount = -1;
static bool linesBefore[2], linesAfter[2];
static bool displayOk;

static bool haveReading;
static double tC, pPa, altM;
static double tMin = 1e9, tMax = -1e9, pMin = 1e12, pMax = -1e12;
static uint32_t nReads, nErrors, lastReadMs;
static int consecutiveErrors;

// ---- helpers -------------------------------------------------------------------------------
static void readLines(bool out[2]) {
    pinMode(PIN_EXT_SDA, INPUT);
    pinMode(PIN_EXT_SCL, INPUT);
    delayMicroseconds(200);
    out[0] = digitalRead(PIN_EXT_SDA);
    out[1] = digitalRead(PIN_EXT_SCL);
}

static void formatList(const bool found[128], char* s, size_t n) {
    s[0] = 0;
    size_t used = 0;
    for (int a = 0x08; a < 0x78; a++)
        if (found[a]) used += snprintf(s + used, n - used, "%s0x%02X", used ? " " : "", a);
    if (!used) strlcpy(s, "none", n);
}

static void scanExt() {
    int c = 0;
    for (int a = 0x08; a < 0x78; a++) {
        Wire.beginTransmission(a);
        extFound[a] = Wire.endTransmission() == 0;
        c += extFound[a];
    }
    char s[400];
    formatList(extFound, s, sizeof s);
    bool changed = c != extCount;
    extCount = c;
    static char last[400];
    if (changed || strcmp(s, last)) { Serial.printf("SCAN EXT %s\n", s); strlcpy(last, s, sizeof last); }
}

static void scanInt() {
    M5.In_I2C.scanID(intFound, 100000);
    int c = 0;
    for (int a = 0x08; a < 0x78; a++) c += intFound[a];
    for (int a = 0; a < 0x08; a++) intFound[a] = false;
    for (int a = 0x78; a < 128; a++) intFound[a] = false;
    char s[400];
    formatList(intFound, s, sizeof s);
    static char last[400];
    if (c != intCount || strcmp(s, last)) { Serial.printf("SCAN INT %s\n", s); strlcpy(last, s, sizeof last); }
    intCount = c;
}

static int readChipId(uint8_t addr) {
    Wire.beginTransmission(addr);
    Wire.write(0x00);
    if (Wire.endTransmission(false) != 0) return -1;
    if (Wire.requestFrom((int)addr, 1) != 1) return -1;
    return Wire.read();
}

static void setNotFound(const char* reason) {
    if (state != State::NotFound || strcmp(stateDetail, reason)) {
        Serial.printf("BMP NOTFOUND reason=%s\n", reason);
        strlcpy(stateDetail, reason, sizeof stateDetail);
    }
    state = State::NotFound;
}

// Look for a BMP390 (chip ID 0x60) or BMP388 (0x50) at 0x77, then 0x76. Identify by chip ID,
// not by an ACK: a BME680/688 also lives at 0x77.
static void tryFindSensor() {
    scanExt();
    for (uint8_t a : {(uint8_t)0x77, (uint8_t)0x76}) {
        if (!extFound[a]) continue;
        int id = readChipId(a);
        if (id != 0x60 && id != 0x50) {
            char r[96];
            snprintf(r, sizeof r, "device at 0x%02X has chip id 0x%02X, not a BMP390 (0x60)", a, id & 0xFF);
            setNotFound(r);
            return;
        }
        if (!bmp.begin_I2C(a, &Wire)) { setNotFound("chip id ok but driver init failed"); return; }
        bmp.setTemperatureOversampling(BMP3_OVERSAMPLING_2X);
        bmp.setPressureOversampling(BMP3_OVERSAMPLING_8X);
        bmp.setIIRFilterCoeff(BMP3_IIR_FILTER_COEFF_3);
        bmp.setOutputDataRate(BMP3_ODR_25_HZ);
        // The first samples after configuring the IIR filter are far off (seen: 870 hPa, 22 C
        // against 1019 hPa, 28 C), so let the filter settle before reporting anything.
        for (int i = 0; i < 5; i++) { bmp.performReading(); delay(40); }
        tMin = 1e9; tMax = -1e9; pMin = 1e12; pMax = -1e12;
        bmpAddr = a; bmpId = id; bmpName = id == 0x60 ? "BMP390" : "BMP388";
        consecutiveErrors = 0;
        state = State::Found;
        snprintf(stateDetail, sizeof stateDetail, "%s at 0x%02X, chip id 0x%02X", bmpName, a, id);
        Serial.printf("BMP FOUND addr=0x%02X id=0x%02X name=%s\n", a, id, bmpName);
        return;
    }
    if (!linesAfter[0] || !linesAfter[1]) setNotFound("SDA/SCL not pulled high: backpack unpowered or not seated");
    else if (extCount == 0) setNotFound("bus is up but no device answers: plug the sensor in");
    else setNotFound("no device at 0x77 or 0x76");
}

static void readSensor() {
    if (!bmp.performReading()) {
        nErrors++;
        if (++consecutiveErrors >= LOST_AFTER_ERRORS) {
            state = State::Lost;
            strlcpy(stateDetail, "sensor stopped answering - unplugged?", sizeof stateDetail);
            Serial.println("BMP LOST");
            haveReading = false;
        }
        return;
    }
    consecutiveErrors = 0;
    nReads++;
    haveReading = true;
    tC = bmp.temperature;
    pPa = bmp.pressure;
    altM = 44330.0 * (1.0 - pow(pPa / 100.0 / SEA_LEVEL_HPA, 0.1903));
    tMin = fmin(tMin, tC); tMax = fmax(tMax, tC);
    pMin = fmin(pMin, pPa); pMax = fmax(pMax, pPa);
    Serial.printf("BMP T=%.2f P=%.1f ALT=%.1f n=%lu err=%lu\n", tC, pPa, altM, (unsigned long)nReads, (unsigned long)nErrors);
}

// ---- drawing -------------------------------------------------------------------------------
static const uint16_t C_BG = 0x0841, C_PANEL = 0x18E3, C_DIM = 0x9CD3, C_OK = 0x2E68, C_BAD = 0xD145, C_WARN = 0xEC40;

static void label(int x, int y, const char* s, const lgfx::IFont* f, uint16_t col, int datum = top_left) {
    canvas.setFont(f);
    canvas.setTextColor(col);
    canvas.setTextDatum(datum);
    canvas.drawString(s, x, y);
}

static void valueBox(int x, int y, int w, const char* name, const char* value, const char* unit, const char* sub) {
    canvas.fillRoundRect(x, y, w, 250, 16, C_PANEL);
    label(x + 24, y + 18, name, &fonts::DejaVu24, C_DIM);
    label(x + 24, y + 70, value, &fonts::DejaVu72, TFT_WHITE);
    label(x + w - 24, y + 12, unit, &fonts::DejaVu40, C_DIM, top_right);   // clear of a 7-digit value
    label(x + 24, y + 200, sub, &fonts::DejaVu18, C_DIM);
}

static void draw() {
    const int W = canvas.width();
    char s[160], s2[160];
    canvas.fillScreen(C_BG);

    // header
    label(24, 20, "Sensor backpack bring-up", &fonts::DejaVu40, TFT_WHITE);
    snprintf(s, sizeof s, "fw %s   up %lus", FW_VERSION, (unsigned long)(millis() / 1000));
    label(W - 24, 32, s, &fonts::DejaVu24, C_DIM, top_right);

    // status banner
    uint16_t col = state == State::Found ? C_OK : state == State::Searching ? C_WARN : C_BAD;
    canvas.fillRoundRect(24, 84, W - 48, 130, 16, col);
    const char* head = state == State::Found ? "" : state == State::Searching ? "SEARCHING..." : state == State::Lost ? "SENSOR LOST" : "BMP390 NOT FOUND";
    if (state == State::Found) { snprintf(s, sizeof s, "%s FOUND  @ 0x%02X", bmpName, bmpAddr); head = s; }
    label(48, 100, head, &fonts::DejaVu56, TFT_WHITE);
    label(48, 170, stateDetail, &fonts::DejaVu24, TFT_WHITE);

    // values
    const int bw = (W - 48 - 2 * 20) / 3, by = 234;
    bool show = state == State::Found && haveReading;
    snprintf(s, sizeof s, show ? "%.2f" : "--", tC);
    snprintf(s2, sizeof s2, nReads ? "min %.2f  max %.2f" : "", tMin, tMax);
    valueBox(24, by, bw, "Temperature", s, "C", s2);
    snprintf(s, sizeof s, show ? "%.2f" : "--", pPa / 100.0);
    snprintf(s2, sizeof s2, nReads ? "%.0f Pa   span %.0f Pa" : "", pPa, pMax - pMin);
    valueBox(24 + bw + 20, by, bw, "Pressure", s, "hPa", s2);
    snprintf(s, sizeof s, show ? "%.1f" : "--", altM);
    snprintf(s2, sizeof s2, "vs %.2f hPa sea level", SEA_LEVEL_HPA);
    valueBox(24 + 2 * (bw + 20), by, bw, "Altitude", s, "m", s2);

    // diagnostics
    int y = 506;
    canvas.fillRoundRect(24, y, W - 48, 190, 16, C_PANEL);
    formatList(extFound, s2, sizeof s2);
    snprintf(s, sizeof s, "Backpack bus G3/G4 @ %lu kHz:  %s", (unsigned long)(EXT_FREQ / 1000), extCount < 0 ? "-" : s2);
    label(48, y + 18, s, &fonts::DejaVu24, TFT_WHITE);
    formatList(intFound, s2, sizeof s2);
    snprintf(s, sizeof s, "Tab5 internal bus G31/G32:  %s", intCount < 0 ? "-" : s2);
    label(48, y + 60, s, &fonts::DejaVu24, C_DIM);
    snprintf(s, sizeof s, "SDA/SCL idle level   5V off: %d/%d   5V on: %d/%d",
             linesBefore[0], linesBefore[1], linesAfter[0], linesAfter[1]);
    label(48, y + 102, s, &fonts::DejaVu24, C_DIM);
    snprintf(s, sizeof s, "reads %lu    errors %lu    every %lu ms", (unsigned long)nReads, (unsigned long)nErrors, (unsigned long)READ_MS);
    label(48, y + 144, s, &fonts::DejaVu24, C_DIM);

    canvas.pushSprite(0, 0);
}

// Boot-time lines are lost if no host is listening yet (e.g. USB still re-enumerating after a
// reset), so the full status is repeated every few seconds.
static void printSummary() {
    char s[400];
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    Serial.printf("BOOT fw=%s board=%d chiprev=%d\n", FW_VERSION, (int)M5.getBoard(), ci.revision);
    Serial.printf("LINES before SDA=%d SCL=%d\n", linesBefore[0], linesBefore[1]);
    Serial.println("EXT5V ON");
    Serial.printf("LINES after SDA=%d SCL=%d\n", linesAfter[0], linesAfter[1]);
    Serial.printf("DISPLAY %s w=%d h=%d\n", displayOk ? "ok" : "FAIL", (int)canvas.width(), (int)canvas.height());
    formatList(extFound, s, sizeof s); Serial.printf("SCAN EXT %s\n", s);
    formatList(intFound, s, sizeof s); Serial.printf("SCAN INT %s\n", s);
    if (state == State::Found) Serial.printf("BMP FOUND addr=0x%02X id=0x%02X name=%s\n", bmpAddr, bmpId, bmpName);
    else Serial.printf("BMP NOTFOUND reason=%s\n", stateDetail);
}

// Send 'S' over serial to get the current frame: "SHOT <w> <h>" line, then w*h RGB565 pixels,
// big-endian (as stored in the sprite). tools/screenshot.py turns it into a PNG.
static void sendScreenshot() {
    if (!displayOk) { Serial.println("SHOT FAIL"); return; }
    const int w = canvas.width(), h = canvas.height();
    Serial.printf("SHOT %d %d\n", w, h);
    Serial.flush();
    const uint8_t* p = (const uint8_t*)canvas.getBuffer();
    size_t left = (size_t)w * h * 2;
    while (left) {
        size_t n = Serial.write(p, left < 4096 ? left : 4096);
        p += n; left -= n;
        if (!n) delay(1);
    }
    Serial.flush();
    Serial.println();
    Serial.println("SHOT END");
}

// ---- main ----------------------------------------------------------------------------------
void setup() {
    Serial.begin(115200);
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(3);                   // landscape, 1280 x 720 (1 is upside down with the keyboard)
    canvas.setColorDepth(16);
    canvas.setPsram(true);
    displayOk = canvas.createSprite(M5.Display.width(), M5.Display.height()) != nullptr;

    esp_chip_info_t ci;
    esp_chip_info(&ci);
    Serial.printf("BOOT fw=%s board=%d chiprev=%d\n", FW_VERSION, (int)M5.getBoard(), ci.revision);
    draw();

    // Power test: switch the M5-Bus 5 V off and check the bus loses its pull-ups, then on again.
    M5.Power.setExtOutput(false);
    delay(300);                                  // let the LDO output and C3 discharge
    readLines(linesBefore);
    Serial.printf("LINES before SDA=%d SCL=%d\n", linesBefore[0], linesBefore[1]);
    M5.Power.setExtOutput(true);                 // EXT5V_EN (IO expander 0x43): powers the backpack
    Serial.println("EXT5V ON");
    delay(100);                                  // LDO + sensor power-up
    readLines(linesAfter);
    Serial.printf("LINES after SDA=%d SCL=%d\n", linesAfter[0], linesAfter[1]);

    Wire.begin(PIN_EXT_SDA, PIN_EXT_SCL, EXT_FREQ);
    Wire.setTimeOut(50);
    scanInt();
    tryFindSensor();
    draw();
}

void loop() {
    M5.update();
    uint32_t now = millis();
    static uint32_t lastScanExt, lastScanInt, lastDraw;

    if (state == State::Found) {
        if (now - lastReadMs >= READ_MS) { lastReadMs = now; readSensor(); }
    } else if (now - lastScanExt >= SCAN_EXT_MS) {
        lastScanExt = now;
        tryFindSensor();
    }
    if (now - lastScanInt >= SCAN_INT_MS) { lastScanInt = now; scanInt(); }
    while (Serial.available()) if (Serial.read() == 'S') sendScreenshot();
    static uint32_t lastSummary;
    if (now - lastSummary >= 5000) { lastSummary = now; printSummary(); }
    if (now - lastDraw >= 250) { lastDraw = now; draw(); }
    delay(5);
}
