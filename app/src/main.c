#include <zephyr/kernel.h>
#include <zephyr/audio/codec.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/usb/class/usbd_uac2.h>
#include <zephyr/sys/printk.h>
#include <string.h>
#include <errno.h>
#include <sample_usbd.h>
#include "feedback.h"
#include "startup_pcm.h"

#define I2S_CODEC_TX DT_ALIAS(i2s_codec_tx)
#define AUDIO_CODEC DT_NODELABEL(audio_codec)
#define AUDIO_I2C DT_BUS(AUDIO_CODEC)
#define DA7212_I2C_ADDR DT_REG_ADDR(AUDIO_CODEC)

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
#define BYTES_PER_SAMPLE (BITS_PER_SAMPLE / 8U)
#define BYTES_PER_SLOT (BYTES_PER_SAMPLE * CHANNELS)

/* Startup chime I2S block sizing */
#define CHIME_FRAMES_PER_BLOCK 960U
#define CHIME_BLOCK_SIZE (CHIME_FRAMES_PER_BLOCK * BYTES_PER_SLOT)
#define CHIME_BLOCK_COUNT 8U

/* USB audio I2S block sizing */
#define HEADPHONES_OUT_TERMINAL_ID UAC2_ENTITY_ID(DT_NODELABEL(out_terminal))
#define FS_SAMPLES_PER_SOF 48
#define HS_SAMPLES_PER_SOF 6
#define MAX_SAMPLES_PER_SOF MAX(FS_SAMPLES_PER_SOF, HS_SAMPLES_PER_SOF)
#define USB_BLOCK_SIZE ((MAX_SAMPLES_PER_SOF + 1) * BYTES_PER_SLOT)
#define USB_BLOCK_COUNT 32

K_MEM_SLAB_DEFINE_STATIC(chime_slab, CHIME_BLOCK_SIZE, CHIME_BLOCK_COUNT, 4);
K_MEM_SLAB_DEFINE_STATIC(usb_tx_slab,
			  ROUND_UP(USB_BLOCK_SIZE, UDC_BUF_GRANULARITY),
			  USB_BLOCK_COUNT, UDC_BUF_ALIGN);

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

static bool startup_pcm_done(void)
{
	return pcm_frame_index >= STARTUP_PCM_FRAME_COUNT;
}

static void fill_startup_pcm_block(int16_t *samples, size_t frames)
{
	for (size_t frame = 0; frame < frames; frame++) {
		int16_t sample = 0;

		if (!startup_pcm_done()) {
			sample = startup_pcm[pcm_frame_index];
			if (++upsample_phase >= UPSAMPLE_RATIO) {
				upsample_phase = 0;
				pcm_frame_index++;
			}
		}
		samples[(frame * CHANNELS) + 0] = sample;
		samples[(frame * CHANNELS) + 1] = sample;
	}
}

static int queue_startup_pcm_block(const struct device *i2s_dev)
{
	void *block;
	int ret;

	if (startup_pcm_done()) {
		return 0;
	}

	ret = k_mem_slab_alloc(&chime_slab, &block, K_MSEC(2000));
	if (ret < 0) {
		return ret;
	}

	fill_startup_pcm_block(block, CHIME_FRAMES_PER_BLOCK);

	ret = i2s_write(i2s_dev, block, CHIME_BLOCK_SIZE);
	if (ret < 0) {
		printk("I2S write failed: %d\n", ret);
		k_mem_slab_free(&chime_slab, block);
	}
	return ret;
}

static int play_startup_chime(const struct device *i2s_dev)
{
	struct i2s_config cfg = {
		.word_size = BITS_PER_SAMPLE,
		.channels = CHANNELS,
		.format = I2S_FMT_DATA_FORMAT_I2S,
		.options = I2S_OPT_BIT_CLK_CONTROLLER |
			   I2S_OPT_FRAME_CLK_CONTROLLER,
		.frame_clk_freq = SAMPLE_RATE_HZ,
		.mem_slab = &chime_slab,
		.block_size = CHIME_BLOCK_SIZE,
		.timeout = 2000,
	};
	int ret;

	ret = i2s_configure(i2s_dev, I2S_DIR_TX, &cfg);
	if (ret < 0) {
		printk("I2S configure (chime) failed: %d\n", ret);
		return ret;
	}

	for (int i = 0; i < 4; i++) {
		ret = queue_startup_pcm_block(i2s_dev);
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
		ret = queue_startup_pcm_block(i2s_dev);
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
	/* Wait for drain to finish before I2S can be reconfigured */
	k_sleep(K_MSEC(500));
	printk("Startup chime complete\n");
	return 0;
}

/* --- USB Audio (UAC2) speaker callbacks --- */

struct usb_speaker_ctx {
	const struct device *i2s_dev;
	bool enabled;
	bool i2s_started;
	bool microframes;
	uint8_t i2s_counter;
	struct feedback_ctx *fb;
};

static void uac2_terminal_update(const struct device *dev, uint8_t terminal,
				  bool enabled, bool microframes,
				  void *user_data)
{
	struct usb_speaker_ctx *ctx = user_data;

	ctx->microframes = microframes;

	if (terminal == HEADPHONES_OUT_TERMINAL_ID) {
		ctx->enabled = enabled;
	}

	if (ctx->enabled) {
		ctx->i2s_counter = 0;
		ctx->i2s_started = false;
		printk("USB Audio enabled\n");
	} else {
		if (ctx->i2s_started) {
			i2s_trigger(ctx->i2s_dev, I2S_DIR_TX,
				    I2S_TRIGGER_DROP);
			ctx->i2s_started = false;
		}
		ctx->i2s_counter = 0;
		printk("USB Audio disabled\n");
	}
}

static void *uac2_get_recv_buf(const struct device *dev, uint8_t terminal,
			       uint16_t size, void *user_data)
{
	void *buf = NULL;
	int ret;

	if (terminal == HEADPHONES_OUT_TERMINAL_ID) {
		ret = k_mem_slab_alloc(&usb_tx_slab, &buf, K_NO_WAIT);
		if (ret != 0) {
			printk("slab alloc fail: %d (size=%u)\n", ret, size);
			buf = NULL;
		}
	} else {
		printk("get_recv_buf: unexpected terminal %d\n", terminal);
	}
	return buf;
}

static void uac2_data_recv(const struct device *dev, uint8_t terminal,
			    void *buf, uint16_t size, void *user_data)
{
	struct usb_speaker_ctx *ctx = user_data;
	int nominal, ret;

	if (!ctx->enabled) {
		k_mem_slab_free(&usb_tx_slab, buf);
		return;
	}

	nominal = ctx->microframes ? HS_SAMPLES_PER_SOF : FS_SAMPLES_PER_SOF;

	if (!size) {
		size = nominal * BYTES_PER_SLOT;
		memset(buf, 0, size);
	}

	ret = i2s_write(ctx->i2s_dev, buf, size);

	if (ctx->i2s_counter < 5) {
		printk("data_recv: sz=%u cnt=%u wr=%d\n",
		       size, ctx->i2s_counter, ret);
	}

	if (ret < 0) {
		ctx->i2s_started = false;
		ctx->i2s_counter = 0;
		i2s_trigger(ctx->i2s_dev, I2S_DIR_TX, I2S_TRIGGER_PREPARE);
		ret = i2s_write(ctx->i2s_dev, buf, size);
		if (ret < 0) {
			k_mem_slab_free(&usb_tx_slab, buf);
			return;
		}
	}

	if (ret == 0) {
		ctx->i2s_counter++;
		if (!ctx->i2s_started && ctx->i2s_counter >= 3) {
			ret = i2s_trigger(ctx->i2s_dev, I2S_DIR_TX,
					  I2S_TRIGGER_START);
			if (ret == 0) {
				ctx->i2s_started = true;
				printk("I2S streaming from USB\n");
			}
		}
	}
}

static void uac2_sof(const struct device *dev, void *user_data)
{
	struct usb_speaker_ctx *ctx = user_data;

	if (ctx->i2s_started) {
		feedback_process(ctx->fb);
	}

	if (!ctx->i2s_started && ctx->enabled && ctx->i2s_counter >= 2) {
		printk("SOF: starting I2S (cnt=%u)\n", ctx->i2s_counter);
		i2s_trigger(ctx->i2s_dev, I2S_DIR_TX, I2S_TRIGGER_START);
		ctx->i2s_started = true;
		feedback_start(ctx->fb, ctx->i2s_counter, ctx->microframes);
		ctx->i2s_counter = 0;
		printk("I2S streaming from USB\n");
	}
}

static struct uac2_ops usb_audio_ops = {
	.sof_cb = uac2_sof,
	.terminal_update_cb = uac2_terminal_update,
	.get_recv_buf = uac2_get_recv_buf,
	.data_recv_cb = uac2_data_recv,
};

static struct usb_speaker_ctx speaker_ctx;

int main(void)
{
	const struct device *const i2s_dev = DEVICE_DT_GET(I2S_CODEC_TX);
	const struct device *const codec_dev = DEVICE_DT_GET(AUDIO_CODEC);
	const struct device *const i2c_dev = DEVICE_DT_GET(AUDIO_I2C);
	const struct device *const uac2_dev =
		DEVICE_DT_GET(DT_NODELABEL(uac2_speaker));
	struct audio_codec_cfg codec_cfg = {0};
	audio_property_value_t volume = {.vol = 57};
	audio_property_value_t unmute = {.mute = false};
	struct usbd_context *usbd;
	int ret;

	printk("RA8P1 DA7212 USB Audio Speaker on %s\n", CONFIG_BOARD_TARGET);

	if (!device_is_ready(i2s_dev) || !device_is_ready(codec_dev) ||
	    !device_is_ready(i2c_dev)) {
		printk("Device not ready\n");
		return 0;
	}

	/* Configure DA7212 codec */
	codec_cfg.dai_route = AUDIO_ROUTE_PLAYBACK;
	codec_cfg.dai_type = AUDIO_DAI_TYPE_I2S;
	codec_cfg.dai_cfg.i2s.word_size = BITS_PER_SAMPLE;
	codec_cfg.dai_cfg.i2s.channels = CHANNELS;
	codec_cfg.dai_cfg.i2s.format = I2S_FMT_DATA_FORMAT_I2S;
	codec_cfg.dai_cfg.i2s.options = I2S_OPT_FRAME_CLK_TARGET |
					I2S_OPT_BIT_CLK_TARGET;
	codec_cfg.dai_cfg.i2s.frame_clk_freq = SAMPLE_RATE_HZ;
	codec_cfg.dai_cfg.i2s.mem_slab = &chime_slab;
	codec_cfg.dai_cfg.i2s.block_size = CHIME_BLOCK_SIZE;

	ret = audio_codec_configure(codec_dev, &codec_cfg);
	if (ret < 0) {
		printk("Codec configure failed: %d\n", ret);
		return 0;
	}

	(void)audio_codec_set_property(codec_dev, AUDIO_PROPERTY_OUTPUT_VOLUME,
				       AUDIO_CHANNEL_ALL, volume);
	(void)audio_codec_set_property(codec_dev, AUDIO_PROPERTY_OUTPUT_MUTE,
				       AUDIO_CHANNEL_ALL, unmute);

	da7212_write_direct(i2c_dev, DA7212_CP_CTRL, 0xf9);
	da7212_write_direct(i2c_dev, DA7212_LINE_GAIN, 0x3f);
	da7212_write_direct(i2c_dev, DA7212_LINE_CTRL, 0xa8);
	da7212_write_direct(i2c_dev, DA7212_SYSTEM_MODES_OUTPUT, 0xf9);
	da7212_write_direct(i2c_dev, DA7212_CP_VOL_THRESHOLD1, 0x32);
	da7212_write_direct(i2c_dev, DA7212_SYSTEM_STATUS, 0x00);
	da7212_write_direct(i2c_dev, DA7212_SYSTEM_ACTIVE, 0x01);
	k_sleep(K_MSEC(20));

	/* Play startup chime */
	play_startup_chime(i2s_dev);

	/* Reconfigure I2S for USB audio block sizes */
	struct i2s_config usb_i2s_cfg = {
		.word_size = BITS_PER_SAMPLE,
		.channels = CHANNELS,
		.format = I2S_FMT_DATA_FORMAT_I2S,
		.options = I2S_OPT_BIT_CLK_CONTROLLER |
			   I2S_OPT_FRAME_CLK_CONTROLLER,
		.frame_clk_freq = SAMPLE_RATE_HZ,
		.mem_slab = &usb_tx_slab,
		.block_size = USB_BLOCK_SIZE,
		.timeout = 0,
	};

	ret = i2s_configure(i2s_dev, I2S_DIR_TX, &usb_i2s_cfg);
	if (ret < 0) {
		printk("I2S configure (USB) failed: %d\n", ret);
		return 0;
	}

	/* Verify USB slab is working */
	{
		void *test;
		int tret = k_mem_slab_alloc(&usb_tx_slab, &test, K_NO_WAIT);
		printk("USB slab test: %d (block_size=%u, num=%u, free=%u)\n",
		       tret, (unsigned)usb_tx_slab.info.block_size,
		       (unsigned)usb_tx_slab.info.num_blocks,
		       (unsigned)k_mem_slab_num_free_get(&usb_tx_slab));
		if (tret == 0) {
			k_mem_slab_free(&usb_tx_slab, test);
		}
	}

	/* Set up USB Audio */
	speaker_ctx.i2s_dev = i2s_dev;
	speaker_ctx.fb = feedback_init();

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
