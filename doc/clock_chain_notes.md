# RA8P1 Audio Clock Chain — Investigation Notes

## Goal

Generate an I2S MCLK that produces exact 48,000 Hz sample rate for USB audio
playback on the EK-RA8P1 with DA7212 codec.

## Clock Chain

```
24 MHz xtal → PLL2 VCO → PLL2 output div → GPTCLK div → GPT period → MCLK
MCLK → SSI CKDV → BCLK → ÷32 → fs
```

Target: fs = 48,000 Hz → BCLK = 1,536,000 Hz → MCLK = 1,536,000 × CKDV.

## Hardware Constraints (from RA8P1 datasheet r01uh1064ej0130)

### PLL2 (page 318-320, 337)

- VCO = 24 MHz × mul.  mul range: 40–300 (fractional: +0, +⅓, +½, +⅔).
- VCO range: 960–2400 MHz.
- Current: mul = 64 → VCO = 1536 MHz.

### PLL2 Output Dividers (PLL2CCR2 register, page 337)

**PLL2P** (bits 3:0) — limited set, NO ÷1 or ÷5:

| Register | Divider |
|----------|---------|
| 0001     | ÷2      |
| 0010     | ÷3      |
| 0011     | ÷4      |
| 0101     | ÷6 (reset default) |
| 0111     | ÷8      |
| 1111     | ÷16     |
| others   | **prohibited** |

**PLL2Q** (bits 7:4) and **PLL2R** (bits 11:8) — wider set, supports ÷5:

Datasheet says available: ÷1.5, ÷2, ÷3, ÷4, ÷5, ÷6, ÷8, ÷9.
PLL2Q/R output max: 1200 MHz.

### BSP Encoding / Hardware Verification

The Zephyr/FSP divider encoding is valid for the current RA8P1 clock chain:

- `pll2p div = <6>` writes PLL2CCR2 P field `0x5`, which is the legal ÷6
  encoding for PLL2P.
- `pll2q div = <5>` writes PLL2CCR2 Q field `0x4`, which is the legal ÷5
  encoding for PLL2Q.
- `gptclk div = <2>` writes GPTCKDIVCR `0x01`, which is ÷2.
- GPTCKCR `0x09` selects PLL2Q as GPTCLK source.

Verified on hardware after flashing the 48 kHz build:

- J-Link register read: `PLL2CCR2 = 0x0445`, `GPTCKDIVCR = 0x01`,
  `GPTCKCR = 0x09`.
- HAMEG HMO724 CH3 frequency measurement at 12 us span:
  mean `6.143849 MHz` for target MCLK `6.144 MHz` (about -25 ppm, within
  scope measurement quantization).

Earlier 5.12 MHz observations came from an older/broken chain and should not
be used for the current configuration.

### GPTCLK (page 320, 368)

- Source: PLL2P, PLL2Q, PLL2R, PLL1P/Q/R, MOSC, HOCO, MOCO.
- Source max: 600 MHz.  Output max: **300 MHz**.
- GPTCKDIVCR register encoding (page 368):

| Register | Divider |
|----------|---------|
| 0000     | ÷1      |
| 0001     | ÷2      |
| 0010     | ÷4      |
| 0011     | ÷6      |
| 0100     | ÷8      |
| 0101     | ÷3      |
| 0110     | ÷5      |
| 0111     | ÷10     |
| 1000     | ÷16     |
| 1001     | ÷32     |

**BSP encoding mismatch**: The Zephyr BSP uses `BSP_CLOCKS_SYS_CLOCK_DIV_*`
macros (designed for SCKDIVCR) for ALL peripheral clock dividers including
GPTCKDIVCR.  Only ÷1 (reg 0), ÷2 (reg 1), and ÷4 (reg 2) happen to have
matching register values between SCKDIVCR and GPTCKDIVCR.  All other values
produce wrong dividers.

### GPT Timer (General PWM Timer)

- 32-bit counter (channels 0–13 on RA8P1).
- Prescaler (TPCS): power-of-2 only (÷1, ÷4, ÷16, ÷64, ÷256, ÷1024).
- Period register (GTPR): `R_GPT_PeriodSet()` writes `period_counts - 1`.
- Output freq = GPTCLK / (prescaler × period_counts).
- DT `divider` property maps to prescaler via `source_div`.

### SSI (I2S) Clock Divider (CKDV)

Available: ÷1, ÷2, ÷3, ÷4, ÷6, ÷8, ÷12, ÷16, ÷24, ÷32, ÷48, ÷64,
÷96, ÷128.

BCLK = MCLK / CKDV.  fs = BCLK / 32 (16-bit stereo).

## The 5³ = 125 Problem

48,000 Hz = 3 × 2⁵ × 5³.  Exact 48 kHz requires dividing the VCO by a
factor that includes 5³ = 125.

Available dividers (PLL2P + GPTCLK + GPT period) provide only factors of
2 and 3.  The factor of 5 is available ONLY through:

1. **PLL2Q or PLL2R ÷5** (one factor of 5)
2. **GPTCKDIVCR ÷5** (one factor of 5, register value 0110, BSP can't set it)
3. **GPT period** (any integer, including multiples of 5)

Minimum total: need 5 × 5 × 5 = 125 distributed across these three knobs.

## Valid Clock Chains for Exact 48 kHz

All solutions enumerated by brute-force (VCO 960–2400, all dividers, all
periods, all CKDV values).  Filtered to GPTCLK ≤ 300 MHz and BSP-safe
GPTCLK dividers (÷1, ÷2, ÷4):

| mul | VCO   | PLL2 out | ÷PLL2 | GPTCLK÷ | GPTCLK  | Period | MCLK    | CKDV | fs    |
|-----|-------|----------|-------|---------|---------|--------|---------|------|-------|
| 48  | 1152  | Q or R   | ÷5    | ÷1      | 230.4   | 25     | 9.216   | 6    | 48000 |
| 64  | 1536  | Q or R   | ÷5    | ÷2      | 153.6   | 25     | 6.144   | 4    | 48000 |
| 64  | 1536  | Q or R   | ÷5    | ÷4      | 76.8    | 25     | 3.072   | 2    | 48000 |
| 48  | 1152  | Q or R   | ÷5    | ÷1      | 230.4   | 50     | 4.608   | 3    | 48000 |
| 96  | 2304  | Q or R   | ÷5    | ÷2      | 230.4   | 25     | 9.216   | 6    | 48000 |

**Every solution requires PLL2Q (or R) ÷5.**  PLL2P cannot produce ÷5.

## Resolved Configuration

The current board overlay uses the second exact 48 kHz solution from the table:

```text
24 MHz XTAL -> PLL2 VCO 1536 MHz
PLL2Q ÷5 -> 307.2 MHz
GPTCLK ÷2 -> 153.6 MHz
GPT PWM period 25 -> MCLK 6.144 MHz
SSIE CKDV ÷4 -> BCLK 1.536 MHz
BCLK ÷32 -> WCLK/fs 48,000 Hz
```

This clock path is exact for local codec/I2S timing, but it is not locked to the USB host SOF clock. USB playback must therefore use asynchronous UAC2 feedback even though both sides nominally run at 48,000 Hz. The board overlay intentionally leaves `sof-synchronized` unset on the UAC2 clock source so Zephyr emits an explicit feedback endpoint for the OUT stream.

## DA7212 Codec PLL

MCLK = 6.144 MHz (128×fs) is not a standard DA7212 "direct MCLK" ratio.
The DA7212 PLL must be enabled to derive internal clocks.

- PLL_CTRL = 0xD0: PLL enable + SRM (auto sample-rate tracking) +
  MCLK square-wave input + INDIV 2–10 MHz range.
- SR = 0x0B: 48 kHz sample rate.
- DAI_CLK_MODE = 0x80: DAI clock enable, BCLK32 (32 bits per WCLK).

The Zephyr DA7212 driver (`da7212.c`) always disables PLL (hardcoded).
PLL configuration is done via direct I2C register writes in `main.c`,
consistent with existing codec setup pattern.

## Verified Current Configuration

Clock: VCO 1536 MHz -> PLL2Q ÷5 = 307.2 MHz -> GPTCLK ÷2 = 153.6 MHz ->
PWM period 25 -> MCLK = 6.144 MHz -> SSI CKDV ÷4 -> BCLK 1.536 MHz ->
fs = 48,000 Hz.

The DA7212 PLL is enabled in `main.c` because MCLK is 128 x fs. The codec is
configured for 48 kHz with `SR = 0x0B`, `DAI_CLK_MODE = 0x80`, and
`PLL_CTRL = 0xD0` after the Zephyr DA7212 driver runs.

## USB Feedback

The UAC2 descriptor advertises a fixed 48 kHz clock source, but not a SOF-synchronized clock source. That distinction matters for long playback: a local -25 ppm to +25 ppm audio clock can still drift by several frames over tens of minutes relative to the host's USB clock. Without feedback, that drift eventually empties or overfills the I2S queue.

`app/src/feedback.c` tracks measured I2S buffer occupancy from the shared slab pool. The feedback value is nominal 48 kHz plus a small correction based on distance from the 12-block prebuffer target. This avoids depending on UAC2 SOF callbacks, which were not delivered by the current RA UDC path during hardware tests.

Long-playback validation also depends on interrupt priority: SSIE0 TX/RX/idle-error interrupts are configured at priority 1, above USBHS at priority 12, so the SSIE DTC reload from `TX_EMPTY` is not starved by USB processing. With SSIE still at priority 12, long playback reproduced as an SSIE TX underflow and repeated `i2s_write()` `-EIO` recovery loops while MCLK remained present.
