// Sample Lua apps, written to /data/apps the first time Bench OS starts (and again if their
// folder is deleted). They're ordinary packages: edit them in the Script Editor.
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "t5desk/lrt.h"
#include "t5desk/plat.h"

/* Hello's icon.png: an original 32 x 32 speech balloon (made with tools, not copied) */
static const uint8_t HELLO_PNG[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x20, 0x08, 0x06, 0x00, 0x00, 0x00, 0x73, 0x7a, 0x7a,
    0xf4, 0x00, 0x00, 0x00, 0xaf, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0xed, 0x56, 0x5b, 0x0a, 0x80,
    0x30, 0x0c, 0x5b, 0x8a, 0x57, 0xd5, 0x43, 0xe9, 0x61, 0xe7, 0x87, 0x0a, 0x32, 0x5a, 0xed, 0xa4,
    0x0f, 0x84, 0x05, 0xf6, 0xa3, 0x5d, 0x13, 0xd3, 0xd9, 0xb5, 0x94, 0x81, 0x64, 0xe0, 0xe1, 0x5d,
    0x8d, 0xe0, 0xa2, 0x20, 0x72, 0x31, 0x27, 0xa4, 0xc0, 0x75, 0xb5, 0xd5, 0xb0, 0x2c, 0x60, 0x39,
    0x29, 0x82, 0xbc, 0xc9, 0x59, 0x25, 0x01, 0x6e, 0xe4, 0x4f, 0x22, 0x48, 0xb3, 0x71, 0x9e, 0x8f,
    0xa5, 0x79, 0x2e, 0xc5, 0x4a, 0xa0, 0xec, 0xdf, 0x70, 0xb2, 0x4e, 0xb8, 0x6d, 0x7d, 0xf1, 0xe6,
    0x0e, 0xf4, 0x96, 0x60, 0xea, 0x4d, 0x6e, 0x8d, 0x7f, 0x9d, 0x81, 0xb6, 0xbe, 0x16, 0x8e, 0xa4,
    0x3b, 0x30, 0x04, 0x20, 0xb2, 0x15, 0x73, 0x97, 0x12, 0xb5, 0x62, 0x6e, 0x01, 0xee, 0xe4, 0x5c,
    0x09, 0xdc, 0x44, 0x48, 0xd7, 0x31, 0x02, 0x07, 0x12, 0x96, 0x4f, 0x35, 0x92, 0x71, 0xe7, 0xe2,
    0x83, 0x4b, 0xe8, 0x6d, 0x44, 0x78, 0x71, 0x03, 0xe1, 0x9d, 0xf0, 0xfc, 0x6a, 0x44, 0xf6, 0x81,
    0x7a, 0xd9, 0xef, 0x41, 0xae, 0x6e, 0x44, 0x5e, 0xe4, 0xda, 0x51, 0xba, 0x96, 0x44, 0xa4, 0x92,
    0x0f, 0x84, 0x60, 0x07, 0xdb, 0xf5, 0x34, 0x1e, 0x55, 0xa2, 0xc1, 0x16, 0x00, 0x00, 0x00, 0x00,
    0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

typedef struct { const char *dir, *manifest, *main; const uint8_t *icon; size_t icon_len; } sample_t;

static const sample_t SAMPLES[] = {
    { "serial-terminal",
      "name = \"Serial Terminal\"\nversion = \"1.0\"\nicon = \"console\"\npermissions = [\"uart\"]\n",
      "-- Serial Terminal: talks to whatever is on the M5-Bus UART (TX G37, RX G38) or RS-485.\n"
      "local w = ui.window{ title = \"Serial Terminal\", w = 380, h = 260 }\n"
      "local port\n"
      "local r = w:row()\n"
      "r:label(\"Port:\")\n"
      "local names = { \"mbus\", \"rs485\" }\n"
      "local bauds = { 9600, 38400, 115200 }\n"
      "local which, baud = 1, 3\n"
      "local status = w:label(\"\")\n"
      "local out = w:label(\"\")\n"
      "local lines = {}\n"
      "local function show(s)\n"
      "  lines[#lines + 1] = s\n"
      "  if #lines > 8 then table.remove(lines, 1) end\n"
      "  out:set(table.concat(lines, \"\\n\"))\n"
      "end\n"
      "local function reopen()\n"
      "  if port then port:close() end\n"
      "  port = uart.open(names[which], bauds[baud])\n"
      "  status:set(names[which] .. \" at \" .. bauds[baud] .. \" baud\")\n"
      "end\n"
      "r:popup({ \"M5-Bus\", \"RS-485\" }, which, function(i) which = i; reopen() end)\n"
      "r:popup({ \"9600\", \"38400\", \"115200\" }, baud, function(i) baud = i; reopen() end)\n"
      "w:field(\"\", function(s) port:write(s .. \"\\r\\n\"); show(\"> \" .. s) end)\n"
      "reopen()\n"
      "timer.every(200, function()\n"
      "  local line = port:readline(50)\n"
      "  if line then show(line) end\n"
      "end)\n", NULL, 0 },
    { "hello",
      "name = \"Hello\"\nversion = \"1.1\"\nicon = \"icon.png\"\npermissions = []\n",
      "-- Hello: a window, a label and a button.\n"
      "local w = ui.window{ title = \"Hello\", w = 240, h = 130 }\n"
      "local lab = w:label(\"Hello from Lua.\")\n"
      "local n = 0\n"
      "w:button(\"Count\", function()\n"
      "  n = n + 1\n"
      "  lab:set(\"Tapped \" .. n .. (n == 1 and \" time\" or \" times\"))\n"
      "end, true)\n", HELLO_PNG, sizeof HELLO_PNG },
    { "blinker",
      "name = \"Blinker\"\nversion = \"1.1\"\nicon = \"lua\"\npermissions = [\"gpio\"]\n",
      "-- Blinker: toggles a pin on the M5-Bus header.\n"
      "-- Wire an LED and a 330 ohm resistor from the pin to GND.\n"
      "local pins = { 16, 17, 45, 47 }\n"
      "local pin, on, period, t = pins[1], false, 500, nil\n"
      "gpio.mode(pin, \"out\")\n"
      "\n"
      "local w = ui.window{ title = \"Blinker\", w = 280, h = 200 }\n"
      "local state = w:label(\"Off\")\n"
      "local function tick()\n"
      "  on = not on\n"
      "  gpio.write(pin, on)\n"
      "  state:set(on and \"On\" or \"Off\")\n"
      "end\n"
      "local function restart()\n"
      "  if t then timer.cancel(t) end\n"
      "  t = timer.every(period, tick)\n"
      "end\n"
      "local r = w:row()\n"
      "r:label(\"Pin:\")\n"
      "r:popup({ \"G16\", \"G17\", \"G45\", \"G47\" }, 1, function(i)\n"
      "  gpio.write(pin, 0)\n"
      "  pin = pins[i]\n"
      "  gpio.mode(pin, \"out\")\n"
      "end)\n"
      "w:label(\"Speed (ms between changes)\")\n"
      "w:slider(100, 1000, period, function(v) period = v; restart() end)\n"
      "w:onclose(function() gpio.write(pin, 0) end)\n"
      "restart()\n" },
    { "sht4x",
      "name = \"Temp & Humidity\"\nversion = \"1.0\"\nicon = \"air\"\npermissions = [\"i2c\", \"sensors\"]\n"
      "autostart = true      # starts at boot (once you've allowed it), so the Data Logger can log it\n",
      "-- Temp & Humidity: a Sensirion SHT4x (SHT40, SHT41, SHT45; Adafruit's STEMMA QT boards) on the\n"
      "-- backpack's I2C bus, as two sensor channels. A template for your own sensor: read the chip,\n"
      "-- push the values. No window: it runs in the background, and autostart in manifest.toml starts\n"
      "-- it at boot. The channels show up in Dashboards, the Data Logger, alerts and Web Sharing.\n"
      "local ADDR = 0x44\n"
      "sensors.channel(\"sht4x.temp\", \"SHT4x temp\", \"\xc2\xb0""C\", 2)       -- id, name, unit, decimals\n"
      "sensors.channel(\"sht4x.rh\", \"SHT4x humidity\", \"%\", 1)\n"
      "local function u16(s, i) return s:byte(i) * 256 + s:byte(i + 1) end\n"
      "timer.every(2000, function()\n"
      "  if not i2c.write(ADDR, 0xFD) then return end    -- measure, high precision (not there: try again later)\n"
      "  sleep(10)\n"
      "  local d = i2c.read(ADDR, nil, 6)                 -- temperature, CRC, humidity, CRC\n"
      "  if not d or #d < 6 then return end\n"
      "  sensors.push(\"sht4x.temp\", -45 + 175 * u16(d, 1) / 65535)\n"
      "  sensors.push(\"sht4x.rh\", math.max(0, math.min(100, -6 + 125 * u16(d, 4) / 65535)))\n"
      "end)\n", NULL, 0 },
    { "pressure-trend",
      "name = \"Pressure Trend\"\nversion = \"1.0\"\nicon = \"lua\"\npermissions = [\"sensors\"]\n",
      "-- Pressure Trend: how fast the BMP390's pressure is changing, in hPa per hour.\n"
      "-- It publishes the result as a sensor channel, \"lua.ptrend\", that Dashboards can chart.\n"
      "sensors.channel(\"lua.ptrend\", \"Pressure trend\", \"hPa/h\", 2)\n"
      "\n"
      "local w = ui.window{ title = \"Pressure Trend\", w = 300, h = 250 }\n"
      "local big = w:label(\"Looking for the BMP390...\")\n"
      "local hint = w:label(\"\")\n"
      "w:chart{ type = \"line\", channels = { \"lua.ptrend\" }, window = 600, height = 110 }\n"
      "\n"
      "local samples = {}            -- { time in ms, hPa }, the last 10 minutes\n"
      "local function update()\n"
      "  local v = sensors.read(\"bmp390.press\")\n"
      "  if not v then big:set(\"No BMP390 found.\"); return end\n"
      "  local now = app.ms()\n"
      "  samples[#samples + 1] = { now, v }\n"
      "  while now - samples[1][1] > 600000 do table.remove(samples, 1) end\n"
      "  if #samples < 3 then big:set(string.format(\"%.2f hPa, measuring...\", v)); return end\n"
      "  local hours = (now - samples[1][1]) / 3600000\n"
      "  local rate = (v - samples[1][2]) / hours\n"
      "  sensors.push(\"lua.ptrend\", rate)\n"
      "  big:set(string.format(\"%+.2f hPa per hour\", rate))\n"
      "  if rate < -1 then hint:set(\"Falling fast: the weather may turn.\")\n"
      "  elseif rate > 1 then hint:set(\"Rising: settling weather.\")\n"
      "  else hint:set(\"Steady.\") end\n"
      "end\n"
      "timer.every(5000, update)\n"
      "update()\n" },
};

static void put(const char *dev, const char *text)
{
    char real[200];
    plat_path(dev, real, sizeof real);
    FILE *f = fopen(real, "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

void lrt_install_samples(void)
{
    for (size_t i = 0; i < sizeof SAMPLES / sizeof SAMPLES[0]; i++) {
        char dir[96], real[200], path[128];
        snprintf(dir, sizeof dir, "/data/apps/%s", SAMPLES[i].dir);
        plat_path(dir, real, sizeof real);
        struct stat st;
        if (stat(real, &st) == 0) {
            /* already there: leave it alone unless it's an older version of the sample */
            lpkg_t have;
            const char *v = strstr(SAMPLES[i].manifest, "version = \"");
            char want[16] = "";
            if (v) sscanf(v + 11, "%15[^\"]", want);
            if (!lrt_read_manifest(dir, &have) || !want[0] || strcmp(have.version, want) >= 0) continue;
        }
        plat_mkdir(real);
        snprintf(path, sizeof path, "%s/manifest.toml", dir);
        put(path, SAMPLES[i].manifest);
        snprintf(path, sizeof path, "%s/main.lua", dir);
        put(path, SAMPLES[i].main);
        if (SAMPLES[i].icon) {
            snprintf(path, sizeof path, "%s/icon.png", dir);
            char r2[200];
            plat_path(path, r2, sizeof r2);
            FILE *f = fopen(r2, "wb");
            if (f) { fwrite(SAMPLES[i].icon, 1, SAMPLES[i].icon_len, f); fclose(f); }
        }
    }
}
