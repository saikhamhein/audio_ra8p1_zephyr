#include <zephyr/kernel.h>
#include <zephyr/audio/codec.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/usb/class/usbd_uac2.h>
#include <zephyr/sys/printk.h>
#include <string.h>
#include <errno.h>
#include <sample_usbd.h>
#include <soc.h>
#include "feedback.h"
#include "startup_pcm.h"

#define I2S_CODEC_TX DT_ALIAS(i2s_codec_tx)
#define AUDIO_CODEC DT_NODELABEL(audio_codec)
#define AUDIO_CLOCK DT_NODELABEL(ssi_audio_clock)
#define AUDIO_I2C DT_BUS(AUDIO_CODEC)
#define DA7212_I2C_ADDR DT_REG_ADDR(AUDIO_CODEC)

#define DA7212_PLL_STATUS 0x03
#define DA7212_SR 0x22
#define DA7212_PLL_CTRL 0x27
#define DA7212_DAI_CLK_MODE 0x28
#define DA7212_CP_CTRL 0x47
#define DA7212_CP_VOL_THRESHOLD1 0x95
#define DA7212_LINE_GAIN 0x4a
#define DA7212_LINE_CTRL 0x6d
#define DA7212_SYSTEM_MODES_OUTPUT 0x51
#define DA7212_SYSTEM_STATUS 0xe0
#define DA7212_SYSTEM_ACTIVE 0xfd

#define SAMPLE_RATE_HZ 48000U
#define UPSAMPLE_RATIO (SAMPLE_RATE_HZ / STARTUP_PCM_SAMPLE_RATE_HZ)
#define CHANNELS 2U
#define BITS_PER_SAMPLE 16U
#define EXPECTED_MCLK_HZ 6144000U
#define EXPECTED_BCLK_HZ (SAMPLE_RATE_HZ * CHANNELS * BITS_PER_SAMPLE)
#define BYTES_PER_SAMPLE (BITS_PER_SAMPLE / 8U)
#define BYTES_PER_SLOT (BYTES_PER_SAMPLE * CHANNELS)

/*
 * I2S block size: 480 stereo frames = 10ms = 1920 bytes.
 * Shared between chime and USB audio — I2S configured ONCE at boot
 * to avoid R_SSI_Close/Open clock glitch that corrupts DA7212.
 *
 * USB audio receives 24-byte microframes and accumulates them into
 * these larger blocks before writing to I2S, because the RA SSIE
 * FIFO+ISR can't sustain 125μs block turnaround.
 */
#define I2S_FRAMES_PER_BLOCK 480U
#define I2S_BLOCK_SIZE (I2S_FRAMES_PER_BLOCK * BYTES_PER_SLOT)
#define I2S_BLOCK_COUNT 32
#define I2S_USB_PREBUF 12

#define HEADPHONES_OUT_TERMINAL_ID UAC2_ENTITY_ID(DT_NODELABEL(out_terminal))
#define FS_SAMPLES_PER_SOF 48
#define HS_SAMPLES_PER_SOF 6
#define MAX_SAMPLES_PER_SOF MAX(FS_SAMPLES_PER_SOF, HS_SAMPLES_PER_SOF)
#define USB_RECV_SIZE ((MAX_SAMPLES_PER_SOF + 1) * BYTES_PER_SLOT)
#define USB_RECV_COUNT 16

K_MEM_SLAB_DEFINE_STATIC(i2s_slab, I2S_BLOCK_SIZE, I2S_BLOCK_COUNT, 4);
K_MEM_SLAB_DEFINE_STATIC(usb_recv_slab,
			  ROUND_UP(USB_RECV_SIZE, UDC_BUF_GRANULARITY),
			  USB_RECV_COUNT, UDC_BUF_ALIGN);

static uint32_t pcm_frame_index;
static uint32_t upsample_phase;

static int da7212_write_direct(const struct device *i2c_dev, uint8_t reg,
			       uint8_t val)
{
	int ret = i2c_reg_write_byte(i2c_dev, DA7212_I2C_ADDR, reg, val);

	if (ret < 0) {
		printk("DA7212 write 0x%02x failed: %d\n", reg, ret);
	}
	return ret;
}

static int da7212_read_direct(const struct device *i2c_dev, uint8_t reg,
			      uint8_t *val)
{
	int ret = i2c_reg_read_byte(i2c_dev, DA7212_I2C_ADDR, reg, val);

	if (ret < 0) {
		printk("DA7212 read 0x%02x failed: %d\n", reg, ret);
	}
	return ret;
}

static void dump_ra_clock_status(const struct device *audio_clk_dev)
{
	uint32_t audio_rate = 0U;
	uint16_t pll2ccr2 = R_SYSTEM->PLL2CCR2;
	int ret;

	ret = clock_control_get_rate(audio_clk_dev, NULL, &audio_rate);
	if (ret < 0) {
		printk("Audio clock get_rate failed: %d\n", ret);
	} else {
		printk("Audio clock device rate: %u Hz\n", audio_rate);
	}

	printk("RA clocks: PLL2CCR2=0x%04x P=0x%x Q=0x%x R=0x%x "
	       "GPTCKCR=0x%02x GPTCKDIVCR=0x%02x GTCLKCR=0x%08x\n",
	       pll2ccr2, pll2ccr2 & 0x0fU, (pll2ccr2 >> 4) & 0x0fU,
	       (pll2ccr2 >> 8) & 0x0fU, R_SYSTEM->GPTCKCR,
	       R_SYSTEM->GPTCKDIVCR, R_GPT_GTCLK->GTCLKCR);
	printk("Expected audio clocks: MCLK=%u Hz BCLK=%u Hz WCLK=%u Hz\n",
	       EXPECTED_MCLK_HZ, EXPECTED_BCLK_HZ, SAMPLE_RATE_HZ);
}

static void dump_da7212_status(const struct device *i2c_dev)
{
	uint8_t pll_status = 0U;
	uint8_t sr = 0U;
	uint8_t dai_clk_mode = 0U;
	uint8_t pll_ctrl = 0U;
	uint8_t line_ctrl = 0U;
	uint8_t system_active = 0U;

	if (da7212_read_direct(i2c_dev, DA7212_PLL_STATUS, &pll_status) == 0 &&
	    da7212_read_direct(i2c_dev, DA7212_SR, &sr) == 0 &&
	    da7212_read_direct(i2c_dev, DA7212_DAI_CLK_MODE,
			       &dai_clk_mode) == 0 &&
	    da7212_read_direct(i2c_dev, DA7212_PLL_CTRL, &pll_ctrl) == 0 &&
	    da7212_read_direct(i2c_dev, DA7212_LINE_CTRL, &line_ctrl) == 0 &&
	    da7212_read_direct(i2c_dev, DA7212_SYSTEM_ACTIVE,
			       &system_active) == 0) {
		printk("DA7212 status: PLL_STATUS=0x%02x SR=0x%02x "
		       "DAI_CLK_MODE=0x%02x PLL_CTRL=0x%02x "
		       "LINE_CTRL=0x%02x SYSTEM_ACTIVE=0x%02x\n",
		       pll_status, sr, dai_clk_mode, pll_ctrl, line_ctrl,
		       system_active);
	}
}

/* --- Startup chime --- */

static bool startup_pcm_done(void)
{
	return pcm_frame_index >= STARTUP_PCM_FRAME_COUNT;
}

static int queue_chime_block(const struct device *i2s_dev)
{
	void *block;
	int ret;

	if (startup_pcm_done()) {
		return 0;
	}
	ret = k_mem_slab_alloc(&i2s_slab, &block, K_MSEC(500));
	if (ret < 0) {
		return ret;
	}

	int16_t *samples = block;

	for (size_t f = 0; f < I2S_FRAMES_PER_BLOCK; f++) {
		int16_t sample = 0;

		if (!startup_pcm_done()) {
			sample = startup_pcm[pcm_frame_index];
			if (++upsample_phase >= UPSAMPLE_RATIO) {
				upsample_phase = 0;
				pcm_frame_index++;
			}
		}
		samples[f * CHANNELS + 0] = sample;
		samples[f * CHANNELS + 1] = sample;
	}

	ret = i2s_write(i2s_dev, block, I2S_BLOCK_SIZE);
	if (ret < 0) {
		k_mem_slab_free(&i2s_slab, block);
	}
	return ret;
}

static int play_startup_chime(const struct device *i2s_dev)
{
	int ret;

	for (int i = 0; i < 4 && !startup_pcm_done(); i++) {
		ret = queue_chime_block(i2s_dev);
		if (ret < 0) {
			return ret;
		}
	}

	ret = i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_START);
	if (ret < 0) {
		return ret;
	}
	printk("Playing startup chime\n");

	while (!startup_pcm_done()) {
		ret = queue_chime_block(i2s_dev);
		if (ret < 0) {
			(void)i2s_trigger(i2s_dev, I2S_DIR_TX,
					  I2S_TRIGGER_DROP);
			return ret;
		}
	}

	ret = i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_DRAIN);
	if (ret < 0) {
		(void)i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_DROP);
	}
	k_sleep(K_MSEC(500));
	printk("Startup chime complete\n");
	return 0;
}

/* --- USB Audio (UAC2) — SYNC endpoint, accumulate into I2S blocks --- */

struct usb_speaker_ctx {
	const struct device *i2s_dev;
	bool enabled;
	bool i2s_started;
	bool microframes;
	uint16_t i2s_blocks_queued;
	void *accum_block;
	size_t accum_offset;
};

static void uac2_terminal_update(const struct device *dev, uint8_t terminal,
				  bool enabled, bool microframes,
				  void *user_data)
{
	struct usb_speaker_ctx *ctx = user_data;

	ctx->microframes = microframes;
	ctx->enabled = enabled;
	if (!enabled) {
		if (ctx->i2s_started) {
			i2s_trigger(ctx->i2s_dev, I2S_DIR_TX,
				    I2S_TRIGGER_DROP);
			ctx->i2s_started = false;
		}
		ctx->i2s_blocks_queued = 0;
		if (ctx->accum_block) {
			k_mem_slab_free(&i2s_slab, ctx->accum_block);
			ctx->accum_block = NULL;
			ctx->accum_offset = 0;
		}
	}
}

static void *uac2_get_recv_buf(const struct device *dev, uint8_t terminal,
			       uint16_t size, void *user_data)
{
	struct usb_speaker_ctx *ctx = user_data;
	void *buf = NULL;

	if (terminal == HEADPHONES_OUT_TERMINAL_ID && ctx->enabled) {
		if (k_mem_slab_alloc(&usb_recv_slab, &buf, K_NO_WAIT) != 0) {
			buf = NULL;
		}
	}
	return buf;
}

static void uac2_data_recv(const struct device *dev, uint8_t terminal,
			    void *buf, uint16_t size, void *user_data)
{
	struct usb_speaker_ctx *ctx = user_data;
	int ret;

	if (!ctx->enabled || !size) {
		k_mem_slab_free(&usb_recv_slab, buf);
		return;
	}

	uint8_t *src = buf;
	size_t remaining = size;

	while (remaining > 0) {
		if (!ctx->accum_block) {
			if (k_mem_slab_alloc(&i2s_slab, &ctx->accum_block,
					     K_NO_WAIT) != 0) {
				break;
			}
			ctx->accum_offset = 0;
		}

		size_t space = I2S_BLOCK_SIZE - ctx->accum_offset;
		size_t copy = MIN(remaining, space);

		memcpy((uint8_t *)ctx->accum_block + ctx->accum_offset,
		       src, copy);
		ctx->accum_offset += copy;
		src += copy;
		remaining -= copy;

		if (ctx->accum_offset >= I2S_BLOCK_SIZE) {
			ret = i2s_write(ctx->i2s_dev, ctx->accum_block,
					I2S_BLOCK_SIZE);
			if (ret < 0) {
				k_mem_slab_free(&i2s_slab, ctx->accum_block);
			} else {
				ctx->i2s_blocks_queued++;
			}
			ctx->accum_block = NULL;
			ctx->accum_offset = 0;

			if (!ctx->i2s_started &&
			    ctx->i2s_blocks_queued >= I2S_USB_PREBUF) {
				ret = i2s_trigger(ctx->i2s_dev, I2S_DIR_TX,
						  I2S_TRIGGER_START);
				if (ret == 0) {
					ctx->i2s_started = true;
				}
			}
		}
	}

	k_mem_slab_free(&usb_recv_slab, buf);
}

static void uac2_buf_release(const struct device *dev, uint8_t terminal,
			      void *buf, void *user_data)
{
}

static void uac2_sof(const struct device *dev, void *user_data)
{
}

static struct uac2_ops usb_audio_ops = {
	.sof_cb = uac2_sof,
	.terminal_update_cb = uac2_terminal_update,
	.get_recv_buf = uac2_get_recv_buf,
	.data_recv_cb = uac2_data_recv,
	.buf_release_cb = uac2_buf_release,
};

static struct usb_speaker_ctx speaker_ctx;

int main(void)
{
	const struct device *const i2s_dev = DEVICE_DT_GET(I2S_CODEC_TX);
	const struct device *const codec_dev = DEVICE_DT_GET(AUDIO_CODEC);
	const struct device *const audio_clk_dev = DEVICE_DT_GET(AUDIO_CLOCK);
	const struct device *const i2c_dev = DEVICE_DT_GET(AUDIO_I2C);
	const struct device *const uac2_dev =
		DEVICE_DT_GET(DT_NODELABEL(uac2_speaker));
	struct audio_codec_cfg codec_cfg = {0};
	struct i2s_config i2s_cfg = {0};
	audio_property_value_t volume = {.vol = 30};
	audio_property_value_t unmute = {.mute = false};
	struct usbd_context *usbd;
	int ret;

	printk("RA8P1 DA7212 USB Audio Speaker on %s\n", CONFIG_BOARD_TARGET);


	if (!device_is_ready(i2s_dev) || !device_is_ready(codec_dev) ||
	    !device_is_ready(audio_clk_dev) || !device_is_ready(i2c_dev)) {
		printk("Device not ready\n");
		return 0;
	}

	dump_ra_clock_status(audio_clk_dev);

	/* Configure DA7212 codec */
	codec_cfg.dai_route = AUDIO_ROUTE_PLAYBACK;
	codec_cfg.dai_type = AUDIO_DAI_TYPE_I2S;
	codec_cfg.dai_cfg.i2s.word_size = BITS_PER_SAMPLE;
	codec_cfg.dai_cfg.i2s.channels = CHANNELS;
	codec_cfg.dai_cfg.i2s.format = I2S_FMT_DATA_FORMAT_I2S;
	codec_cfg.dai_cfg.i2s.options = I2S_OPT_FRAME_CLK_TARGET |
					I2S_OPT_BIT_CLK_TARGET;
	codec_cfg.dai_cfg.i2s.frame_clk_freq = SAMPLE_RATE_HZ;
	codec_cfg.dai_cfg.i2s.mem_slab = &i2s_slab;
	codec_cfg.dai_cfg.i2s.block_size = I2S_BLOCK_SIZE;

	ret = audio_codec_configure(codec_dev, &codec_cfg);
	if (ret < 0) {
		printk("Codec configure failed: %d\n", ret);
		return 0;
	}

	(void)audio_codec_set_property(codec_dev, AUDIO_PROPERTY_OUTPUT_VOLUME,
				       AUDIO_CHANNEL_ALL, volume);
	(void)audio_codec_set_property(codec_dev, AUDIO_PROPERTY_OUTPUT_MUTE,
				       AUDIO_CHANNEL_ALL, unmute);

	da7212_write_direct(i2c_dev, DA7212_SR, 0x0b);
	da7212_write_direct(i2c_dev, DA7212_DAI_CLK_MODE, 0x80);
	da7212_write_direct(i2c_dev, DA7212_PLL_CTRL, 0xd0);
	da7212_write_direct(i2c_dev, DA7212_CP_CTRL, 0xf9);
	da7212_write_direct(i2c_dev, DA7212_LINE_GAIN, 0x3f);
	da7212_write_direct(i2c_dev, DA7212_LINE_CTRL, 0xa8);
	da7212_write_direct(i2c_dev, DA7212_SYSTEM_MODES_OUTPUT, 0xf9);
	da7212_write_direct(i2c_dev, DA7212_CP_VOL_THRESHOLD1, 0x32);
	da7212_write_direct(i2c_dev, DA7212_SYSTEM_STATUS, 0x00);
	da7212_write_direct(i2c_dev, DA7212_SYSTEM_ACTIVE, 0x01);
	k_sleep(K_MSEC(20));
	dump_da7212_status(i2c_dev);

	/* Configure I2S ONCE — shared between chime and USB.
	 * Never reconfigure to avoid BCLK/WCLK glitch to DA7212.
	 */
	i2s_cfg.word_size = BITS_PER_SAMPLE;
	i2s_cfg.channels = CHANNELS;
	i2s_cfg.format = I2S_FMT_DATA_FORMAT_I2S;
	i2s_cfg.options = I2S_OPT_BIT_CLK_CONTROLLER |
			  I2S_OPT_FRAME_CLK_CONTROLLER;
	i2s_cfg.frame_clk_freq = SAMPLE_RATE_HZ;
	i2s_cfg.mem_slab = &i2s_slab;
	i2s_cfg.block_size = I2S_BLOCK_SIZE;
	i2s_cfg.timeout = 0;

	ret = i2s_configure(i2s_dev, I2S_DIR_TX, &i2s_cfg);
	if (ret < 0) {
		printk("I2S configure failed: %d\n", ret);
		return 0;
	}

	play_startup_chime(i2s_dev);

	/* Set up USB Audio */
	speaker_ctx.i2s_dev = i2s_dev;

	usbd_uac2_set_ops(uac2_dev, &usb_audio_ops, &speaker_ctx);

	usbd = sample_usbd_init_device(NULL);
	if (!usbd) {
		printk("USBD init failed\n");
		return 0;
	}

	ret = usbd_enable(usbd);
	if (ret) {
		printk("USBD enable failed: %d\n", ret);
		return 0;
	}

	printk("USB Audio enabled, connect USB HS port to PC\n");
	return 0;
}
