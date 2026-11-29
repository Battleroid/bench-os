// Keyboard probe for the Tab5 keyboard on Ext.Port1 (10-pin header: G0, G1, G49, G50, 5 V).
// Serial lines:
//   SCAN sda=<n> scl=<n> <addr> ... | none     I2C scan of each candidate pin pair (5 V on)
//   KBD AT addr=0xNN sda=<n> scl=<n>           the device it settled on
//   KBD REGS <64 bytes from reg 0>             repeated every 3 s
//   KBD CHG reg=0xNN old=0xNN new=0xNN t=<ms>  a register changed (key activity)
//   KBD RAW <8 bytes> t=<ms>                    plain read (no register write) changed
//   PIN CHG pin=<n> lvl=<0|1> t=<ms>           an Ext.Port pin not used for I2C toggled
#include <Arduino.h>
#include <M5Unified.h>
#include <Wire.h>

static const int PAIRS[][2] = {{0, 1}, {1, 0}, {49, 50}, {50, 49}};
static int sda = -1, scl = -1, addr = -1;
static uint8_t last[64], lastRaw[8];
static int spare[2], spareLvl[2];

static bool readRegs(uint8_t* b) {
    Wire.beginTransmission(addr); Wire.write(0x00);
    if (Wire.endTransmission(false)) return false;
    return Wire.requestFrom(addr, 64) == 64 && Wire.readBytes(b, 64) == 64;
}
static bool readRaw(uint8_t* b) { return Wire.requestFrom(addr, 8) == 8 && Wire.readBytes(b, 8) == 8; }
static int reg1(int r) { Wire.beginTransmission(addr); Wire.write(r); if (Wire.endTransmission(false)) return -1; if (Wire.requestFrom(addr, 1) != 1) return -2; return Wire.read(); }
static int map256[256];
static void dumpMap(const char* tag) {
    Serial.printf("MAP %s", tag);
    for (int r = 0; r < 256; r++) { int v = reg1(r); map256[r] = v; if (v < 0) Serial.print(" --"); else Serial.printf(" %02X", v); }
    Serial.println();
}

static void scanAll() {
    for (auto& p : PAIRS) {
        Wire.end();
        if (!Wire.begin(p[0], p[1], 100000)) continue;
        Wire.setTimeOut(20);
        Serial.printf("SCAN sda=%d scl=%d", p[0], p[1]);
        int n = 0;
        for (int a = 0x08; a < 0x78; a++) {
            Wire.beginTransmission(a);
            if (Wire.endTransmission() == 0) {
                Serial.printf(" 0x%02X", a); n++;
                if (addr < 0) { addr = a; sda = p[0]; scl = p[1]; }
            }
        }
        if (!n) Serial.print(" none");
        Serial.println();
    }
}

void setup() {
    Serial.begin(115200);
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(3);
    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.setFont(&fonts::DejaVu24);
    M5.Power.setExtOutput(true);                 // 5 V to the Ext.Port and M5-Bus
    delay(500);
    scanAll();
    if (addr >= 0) {
        Wire.end(); Wire.begin(sda, scl, 100000); Wire.setTimeOut(20);
        readRegs(last); readRaw(lastRaw);
        dumpMap("boot");
        int k = 0;
        for (int pin : {0, 1, 49, 50}) if (pin != sda && pin != scl && k < 2) { spare[k] = pin; pinMode(pin, INPUT); spareLvl[k] = digitalRead(pin); k++; }
    }
    char s[96];
    snprintf(s, sizeof s, addr >= 0 ? "Keyboard probe: device 0x%02X on G%d/G%d. Press keys." : "Keyboard probe: no I2C device on Ext.Port1", addr, sda, scl);
    M5.Display.drawString(s, 20, 20);
}

void loop() {
    static uint32_t lastRep;
    if (millis() - lastRep > 3000) {
        lastRep = millis();
        if (addr < 0) { scanAll(); return; }
        Serial.printf("KBD AT addr=0x%02X sda=%d scl=%d\nKBD REGS", addr, sda, scl);
        for (int i = 0; i < 64; i++) Serial.printf(" %02X", last[i]);
        Serial.println();
    }
    if (addr < 0) { delay(50); return; }
    uint8_t cur[64], raw[8];
    for (int r = 0; r < 256; r++) { int v = reg1(r); if (v >= 0 && v != map256[r]) { Serial.printf("MAP CHG reg=0x%02X old=0x%02X new=0x%02X t=%lu\n", r, map256[r] & 0xFF, v, millis()); map256[r] = v; } }
    if (readRegs(cur))
        for (int i = 0; i < 64; i++)
            if (cur[i] != last[i]) { Serial.printf("KBD CHG reg=0x%02X old=0x%02X new=0x%02X t=%lu\n", i, last[i], cur[i], millis()); last[i] = cur[i]; }
    if (readRaw(raw) && memcmp(raw, lastRaw, 8)) {
        Serial.print("KBD RAW");
        for (int i = 0; i < 8; i++) Serial.printf(" %02X", raw[i]);
        Serial.printf(" t=%lu\n", millis());
        memcpy(lastRaw, raw, 8);
    }
    for (int k = 0; k < 2; k++) {
        int l = digitalRead(spare[k]);
        if (l != spareLvl[k]) { Serial.printf("PIN CHG pin=%d lvl=%d t=%lu\n", spare[k], l, millis()); spareLvl[k] = l; }
    }
    delay(5);
}
