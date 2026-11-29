# Tab5 keyboard protocol (reverse-engineered 2026-11-28)

Worked out by probing (`probes/kbd`). There are no public docs. Verified on Casey's unit with a full sweep of all 70 keys.

## Bus
- Connector: **Ext.Port1** (10-pin 2.54 mm header). I2C **SDA = G0, SCL = G1**, tested at 100 kHz.
- Address: **0x6D**. Register 0xFF reads back 0x6D, register 0xFE reads 0x01.
- Power: the Ext.Port 5 V rail. Switch it on with EXT5V_EN on IO expander 0x43, which is `M5.Power.setExtOutput(true)` in M5Unified. With 5 V off, the device doesn't answer.
- No interrupt line found: G49 and G50 never toggled. Poll the registers instead.

## Registers
The chip decodes only the upper nibble of the register address: each 16-register block mirrors itself (0x2X are all the same register).

| Reg | Meaning |
|---|---|
| 0x00–0x03 | `07 01 xx 14`. Probably ID and version. Byte 2 is the same flag as 0x02 |
| 0x02 | `1` while a key event is pending or held, `0` otherwise |
| 0x10–0x1F | `00` (unknown: maybe LED or config) |
| 0x20 | **Key event**: `FF` = none. **Bit 7 = 1 means key down, bit 7 = 0 means key up.** The low 7 bits are the key code |
| 0x30–0x3F | `FF` |
| 0xFE / 0xFF | `01` / `6D` |

Each press produces a down event, then `FF`, then an up event, then `FF`. Each event stays readable for about 130 ms. A plain read with no register write returns 8 bytes like `01 01 14 07 …` (status first).

**Driver sketch:**
- Poll 0x20 every 10–20 ms.
- On a change to something other than `FF`, emit down or up from bit 7, using code `v & 0x7F`.
- Track modifier state on the host: Aa = shift, sym, ctrl and alt.
- Do auto-repeat on the host.

## Key codes: code = row × 16 + column

| Row | col 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | A | B | C | D |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 (0x0_) | esc | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 0 | - | + | del |
| 1 (0x1_) | \` ~ | ! ? | @ | # | $ | % | ^ | & | \* / | ( < | ) > | \[ { | \] } | \\ \| |
| 2 (0x2_) | tab | Q | W | E | R | T | Y | U | I | O | P | ; : | ' " | ← backspace |
| 3 (0x3_) | sym | Aa (shift) | A | S | D | F | G | H | J | K | L | ▲ | \_ = | ok ↵ |
| 4 (0x4_) | ctrl | alt | Z | X | C | V | B | N | M | . , | ◀ | ▼ | ▶ | space |

The blue legends (second symbols) are presumably the **sym** layer, and **Aa** is shift. The two small LEDs below alt and Z are probably the lock indicators; how to drive them is still unknown, and 0x10 is the first register to try.
