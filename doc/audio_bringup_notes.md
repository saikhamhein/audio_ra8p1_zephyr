# EK-RA8P1 DA7212 Audio Bring-Up Notes

These notes capture the working Zephyr configuration for playing a finite embedded PCM startup chime on the Renesas EK-RA8P1 EVK with the on-board DA7212 codec.

## Goal

Generate a short embedded PCM startup chime from Zephyr to verify the complete clock, I2S, codec, and analog output path without leaving playback running indefinitely.

The current app plays a flash-resident mono 16-bit PCM chime through the stereo I2S path at boot, then drains the I2S TX stream so audio output stops after the clip completes without truncating the queued tail. The clip is about 1.35 seconds long and uses lower musical tones instead of the harsher 1 kHz test tone.

## Hardware Connections

DA7212 is connected to RA8P1 as follows:

| DA7212 signal | RA8P1 pin | Notes |
| --- | --- | --- |
| MCLK | PD06 | Generated using GPT/PWM as a 12.288 MHz clock. |
| BCLK | P403 | SSIE0 bit clock. |
| WCLK/LRCLK | P404 | SSIE0 frame clock. |
| DATIN | P405 | MCU TX data into codec. This must be connected for I2S playback. |
| DATOUT | P406 | Codec data out to MCU, unused by the current playback-only app. |
| SCL | P512/SCL1 | I2C control, codec address 0x1a. |
| SDA | P511/SDA1 | I2C control, codec address 0x1a. |

A missing DATIN/I2S data connection caused the codec and clocks to look correct while no I2S audio was heard.

## Clocking

The DA7212 needs MCLK. The Zephyr DA7212 binding used here supports `clock-source = "MCLK"`; BCLK/PLL-only operation was not used.

The working MCLK target is:

- MCLK: 12.288 MHz
- Sample rate: 16 kHz
- Stereo, 16-bit I2S
- BCLK expected from SSIE: 16 kHz * 2 channels * 16 bits = 512 kHz

A PWM-generated MCLK is provided on PD06 using GPT channel 2. To avoid fractional PWM ticks, PLL2/GPTCLK were retuned so GPTCLK is exactly divisible by 12.288 MHz:

- PLL2 input: XTAL
- PLL2 multiplier: 64
- PLL2P: 307.2 MHz
- GPTCLK: 307.2 MHz
- PWM period: 25 GPTCLK ticks
- MCLK: 307.2 MHz / 25 = 12.288 MHz

This also removes the Zephyr warning:

```text
clock_control_pwm: Target clock frequency cannot be expressed in PWM clock ticks
```

Important local FSP/clock fix:

- `BSP_CFG_PLL2_DIV` must use the `pll2` devicetree node, not `pll`.
- `BSP_CFG_GPT_COUNT_CLOCK_SOURCE` must be `0` for this configuration so FSP does not bypass GPTCLK and silently use PCLKD.

## Devicetree Configuration

The overlay enables:

- `i2s0` on SSIE0 pins P403-P406.
- `pwm2` on PD06 for MCLK generation.
- A `pwm-clock` child at 12.288 MHz.
- DA7212 on `iic1` at address `0x1a`, using the PWM clock as `mclk`.

Relevant nodes are in:

```text
app/boards/ek_ra8p1_r7ka8p1kflcac_cm85.overlay
```

## Codec Configuration Lessons

The upstream Zephyr DA7212 driver configures the DAC, mixout, and headphone path, but on this EVK the audible output also required enabling the line/output path directly through DA7212 registers.

The required direct writes after `audio_codec_configure()` are:

| Register | Value | Purpose |
| --- | --- | --- |
| `CP_CTRL` (`0x47`) | `0xf9` | Charge pump setup matching the known-good reference sequence. |
| `LINE_GAIN` (`0x4a`) | `0x3f` | Set line/output gain. |
| `LINE_CTRL` (`0x6d`) | `0xa8` | Enable line/output amplifier and output enable path. |
| `SYSTEM_MODES_OUTPUT` (`0x51`) | `0xf9` | Submit output power modes for DAC, headphone, and line/output path. |
| `CP_VOL_THRESHOLD1` (`0x95`) | `0x32` | Charge pump volume threshold from the reference sequence. |
| `SYSTEM_STATUS` (`0xe0`) | `0x00` | Clears startup/status state before activation. |
| `SYSTEM_ACTIVE` (`0xfd`) | `0x01` | Activates the DA7212 system controller. |

Without the line/output writes, the codec registers and MCLK can look healthy but the observed output remains silent on the tested board output path.

Useful expected status after activation:

- `PLL_STATUS` reads `0x0c`, meaning MCLK is detected and PLL bypass/system clock status is good for this MCLK configuration.
- `SYSTEM_ACTIVE` reads `0x01`.
- `LINE_CTRL` reads `0xa8` in the working audio-output build.

## I2S Configuration

The app configures the codec as I2S target/slave and RA SSIE as I2S controller/master:

- DA7212 options: `I2S_OPT_FRAME_CLK_TARGET | I2S_OPT_BIT_CLK_TARGET`
- RA SSIE options: `I2S_OPT_FRAME_CLK_CONTROLLER | I2S_OPT_BIT_CLK_CONTROLLER`
- Data format: `I2S_FMT_DATA_FORMAT_I2S`
- Word size: 16-bit
- Channels: 2
- Frame rate: 16 kHz

The startup audio is stored in `app/src/startup_pcm.h` as 16 kHz signed 16-bit mono PCM and copied to both I2S channels during playback. The PCM clip uses smooth attack/decay fades to avoid startup and end clicks.

## Bring-Up Checklist

1. Verify I2C communication with DA7212 at `0x1a`.
2. Verify MCLK on PD06 is 12.288 MHz.
3. Verify BCLK on P403 is about 512 kHz during I2S playback.
4. Verify WCLK/LRCLK on P404 is 16 kHz during I2S playback.
5. Verify DATIN/P405 is connected and toggling during I2S playback.
6. Confirm `PLL_STATUS = 0x0c` and `SYSTEM_ACTIVE = 0x01` after codec setup.
7. Confirm `LINE_CTRL = 0xa8` for the working output path.
8. Confirm the startup PCM chime plays once at boot and then stops.

## Known Tooling Notes

The project was built using a conda environment named `zephyr-ra8p1` containing Zephyr Python tooling and host build tools.

Build:

```sh
PATH=/home/sai/miniconda3/envs/zephyr-ra8p1/bin:$PATH ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb GNUARMEMB_TOOLCHAIN_PATH=/usr west build -p always -b ek_ra8p1/r7ka8p1kflcac/cm85 app
```

Flash:

```sh
PATH=/home/sai/miniconda3/envs/zephyr-ra8p1/bin:$PATH ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb GNUARMEMB_TOOLCHAIN_PATH=/usr west flash -r jlink
```

The J-Link flash runner may report a final `Writing target memory failed` after erase/program/verify already succeeded. This post-verify error has no impact on the flashed image and can be ignored if the log shows flash erase, program, and verify all completed successfully.
