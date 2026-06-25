# RA8P1 EVK Zephyr Workspace

This workspace is initialized from the upstream Zephyr manifest for the Renesas EK-RA8P1 board.

## Environment

```sh
conda activate zephyr-ra8p1
export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
export GNUARMEMB_TOOLCHAIN_PATH=/usr
```

The conda environment contains Zephyr's Python tooling (`west`) and Python requirements, plus host tools such as CMake, Ninja, dtc, gperf, ccache, make, git, and wget.

## Build

Build the local app for the Cortex-M85 boot core:

```sh
west build -b ek_ra8p1/r7ka8p1kflcac/cm85 app
```

Build for the Cortex-M33 secondary core using Zephyr sysbuild:

```sh
west build --sysbuild -b ek_ra8p1/r7ka8p1kflcac/cm33 app
```

## Flash

Connect the EK-RA8P1 on-board J-Link USB port, then flash with:

```sh
west flash -r jlink
```

The board's Zephyr runner config uses J-Link device `R7KA8P1KF_CPU0` for CM85 and `R7KA8P1KF_CPU1` for CM33.

The J-Link runner may report a final `Writing target memory failed` after erase, program, and verify have already succeeded. This post-verify error has no impact on the flashed image and can be ignored when the log shows successful verify.

## Audio Bring-Up Notes

See [doc/audio_bringup_notes.md](doc/audio_bringup_notes.md) for EK-RA8P1 DA7212 clock, I2S, codec, and output-path bring-up notes.

Current 48 kHz audio configuration:

- Playback rate: 48,000 Hz.
- MCLK on PD06: 6.144 MHz from PLL2Q/GPT/PWM.
- BCLK on P403: 1.536 MHz for stereo 16-bit I2S.
- WCLK/LRCLK on P404: 48.000 kHz.
- USB Audio Class 2 OUT stream is asynchronous and uses explicit feedback, because the codec/I2S clock is free-running relative to the USB host SOF clock.
- Clock baseline was verified on scope CH3 with HAMEG HMO724 and live J-Link clock-register reads.

Clock-chain details are in [doc/clock_chain_notes.md](doc/clock_chain_notes.md).
The long-playback SSIE underflow root cause and fix are documented in
[doc/usb_audio_long_playback_underflow.md](doc/usb_audio_long_playback_underflow.md).
