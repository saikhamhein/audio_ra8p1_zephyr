# USB Audio Long-Playback Underflow Note

Date: 2026-06-25

This note documents the RA8P1 DA7212 USB audio failure where playback stopped
after running for a long time. The verified baseline is commit `60112e6`,
tagged `known-good-48khz-longplay-audio`.

## Symptom

- USB audio playback started normally at 48 kHz.
- After extended playback, audio stopped while the USB sink still appeared
  active on the host.
- The failure was not deterministic by wall-clock time, but reproduced during
  soak tests.

## Evidence

- Scope CH3 still measured the codec MCLK when playback had failed, so the
  6.144 MHz clock path was not disappearing.
- RAM debug snapshots showed the USB stream enabled, but the I2S path had
  entered write-failure/recovery loops.
- The event ring showed repeated `I2S_STARTED -> I2S_WRITE_FAIL(-EIO) ->
  I2S_PREPARE` cycles.
- The failing state occurred with many I2S blocks still owned by the driver,
  so it was not simply an empty application buffer.
- The RA UDC path did not deliver UAC2 SOF callbacks in this setup
  (`sof_count` stayed at zero), so feedback could not depend on SOF-driven
  buffer accounting.

## Root Cause

The RA SSIE TX path was underflowing.

The Zephyr RA SSIE driver arms the next DTC transfer from the FSP
`I2S_EVENT_TX_EMPTY` callback. The FSP requires the next `R_SSI_Write()` to be
loaded before the small SSIE FIFO drains. If that reload is delayed too long,
SSIE raises a transmit underflow and later `i2s_write()` calls fail with
`-EIO`.

In the old baseline, SSIE TX/RX/idle-error interrupts and USBHS were all
priority `12`. Under active USB audio traffic, USB processing could delay the
SSIE `TX_EMPTY` handling long enough to miss the FIFO reload window.

## Fix

1. Raised SSIE0 TX/RX/idle-error interrupt priority above USBHS:

   ```dts
   &i2s0 {
       interrupts = <93 1>, <94 1>, <95 1>;
   };
   ```

   USBHS remains priority `12`. This lets SSIE DTC reloads preempt USB work.

2. Kept the UAC2 OUT stream asynchronous by leaving `sof-synchronized` unset,
   so Zephyr exposes an explicit feedback endpoint.

3. Reworked USB feedback to use measured I2S slab occupancy instead of SOF
   callbacks. The controller nudges the host around a 12-block target buffer.

4. Increased the application I2S slab pool to 64 blocks while the RA SSIE
   driver TX queue remains 32 blocks deep. This prevents the driver queue from
   owning every application slab.

5. Added RAM-resident debug counters and an event ring in `audio_dbg` so the
   state can be sampled non-invasively with J-Link memory reads.

## Verification

The fixed firmware was flashed and tested with active PipeWire playback through
the RA8P1 USB speaker sink.

Final 45-minute soak result:

```text
run=1
i2s_fail=0
qfull=0
alloc_fail=0
dropped=0
i2s_drop=0
blocks=12
i2s_free=51
MCLK=6.143344E+06 on HAMEG HMO724 CH3
```

Build result:

```text
FLASH: 135008 B / 768 KB (17.17%)
RAM:   174488 B / 1 MB  (16.64%)
```

## If This Regresses

1. Confirm MCLK, BCLK, and WCLK are still present on the scope.
2. Read `audio_dbg` from RAM and check:
   - `i2s_fail`
   - `qfull`
   - `alloc_fail`
   - `i2s_drop`
   - `blocks`
   - `i2s_free`
   - `feedback_value`
3. If `i2s_fail` increases with `last_i2s=-5`, check SSIE interrupt priority
   first.
4. If `alloc_fail` increases and `i2s_free` reaches zero, check feedback,
   slab count, and driver queue ownership.
5. If MCLK disappears, debug the PLL2/GPT/PWM clock chain instead of the USB
   audio path.
