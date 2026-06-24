#include <zephyr/kernel.h>
#include <zephyr/audio/codec.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/sys/printk.h>
#include <string.h>
#include <errno.h>
#include "startup_pcm.h"

#define I2S_CODEC_TX DT_ALIAS(i2s_codec_tx)
#define AUDIO_CODEC DT_NODELABEL(audio_codec)
#define AUDIO_I2C DT_BUS(AUDIO_CODEC)
#define DA7212_I2C_ADDR DT_REG_ADDR(AUDIO_CODEC)

#define DA7212_STATUS1 0x02
#define DA7212_PLL_STATUS 0x03
#define DA7212_SR 0x22
#define DA7212_REFERENCES 0x23
#define DA7212_PLL_CTRL 0x27
#define DA7212_DAI_CLK_MODE 0x28
#define DA7212_DAI_CTRL 0x29
#define DA7212_DIG_ROUTING_DAC 0x2a
#define DA7212_CP_CTRL 0x47
#define DA7212_CP_VOL_THRESHOLD1 0x95
#define DA7212_HP_L_GAIN 0x48
#define DA7212_HP_R_GAIN 0x49
#define DA7212_LINE_GAIN 0x4a
#define DA7212_SYSTEM_MODES_OUTPUT 0x51
#define DA7212_DAC_L_CTRL 0x69
#define DA7212_DAC_R_CTRL 0x6a
#define DA7212_HP_L_CTRL 0x6b
#define DA7212_HP_R_CTRL 0x6c
#define DA7212_LINE_CTRL 0x6d
#define DA7212_MIXOUT_L_CTRL 0x6e
#define DA7212_MIXOUT_R_CTRL 0x6f
#define DA7212_SYSTEM_STATUS 0xe0
#define DA7212_SYSTEM_ACTIVE 0xfd

#define SAMPLE_RATE_HZ 48000U
#define UPSAMPLE_RATIO (SAMPLE_RATE_HZ / STARTUP_PCM_SAMPLE_RATE_HZ)
#define CHANNELS 2U
#define BITS_PER_SAMPLE 16U
#define BYTES_PER_SAMPLE (BITS_PER_SAMPLE / 8U)
#define FRAMES_PER_BLOCK 960U
#define BLOCK_SIZE (FRAMES_PER_BLOCK * CHANNELS * BYTES_PER_SAMPLE)
#define BLOCK_COUNT 8U
#define I2S_TIMEOUT_MS 2000U

K_MEM_SLAB_DEFINE_STATIC(tx_slab, BLOCK_SIZE, BLOCK_COUNT, 4);

static uint32_t pcm_frame_index;
static uint32_t upsample_phase;

static int da7212_write_direct(const struct device *i2c_dev, uint8_t reg, uint8_t val)
{
	int ret = i2c_reg_write_byte(i2c_dev, DA7212_I2C_ADDR, reg, val);

	if (ret < 0) {
		printk("DA7212 write 0x%02x failed: %d\n", reg, ret);
	}

	return ret;
}

static void da7212_dump_reg(const struct device *i2c_dev, uint8_t reg, const char *name)
{
	uint8_t val = 0;
	int ret = i2c_reg_read_byte(i2c_dev, DA7212_I2C_ADDR, reg, &val);

	if (ret < 0) {
		printk("DA7212 %-16s 0x%02x read failed: %d\n", name, reg, ret);
		return;
	}

	printk("DA7212 %-16s 0x%02x = 0x%02x\n", name, reg, val);
}

static void da7212_dump_playback_regs(const struct device *i2c_dev)
{
	da7212_dump_reg(i2c_dev, DA7212_PLL_STATUS, "PLL_STATUS");
	da7212_dump_reg(i2c_dev, DA7212_DAI_CTRL, "DAI_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_CP_CTRL, "CP_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_HP_L_GAIN, "HP_L_GAIN");
	da7212_dump_reg(i2c_dev, DA7212_HP_R_GAIN, "HP_R_GAIN");
	da7212_dump_reg(i2c_dev, DA7212_LINE_GAIN, "LINE_GAIN");
	da7212_dump_reg(i2c_dev, DA7212_SYSTEM_MODES_OUTPUT, "SYSTEM_MODES_OUT");
	da7212_dump_reg(i2c_dev, DA7212_DAC_L_CTRL, "DAC_L_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_DAC_R_CTRL, "DAC_R_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_HP_L_CTRL, "HP_L_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_HP_R_CTRL, "HP_R_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_LINE_CTRL, "LINE_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_MIXOUT_L_CTRL, "MIXOUT_L_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_MIXOUT_R_CTRL, "MIXOUT_R_CTRL");
	da7212_dump_reg(i2c_dev, DA7212_SYSTEM_STATUS, "SYSTEM_STATUS");
	da7212_dump_reg(i2c_dev, DA7212_SYSTEM_ACTIVE, "SYSTEM_ACTIVE");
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

	ret = k_mem_slab_alloc(&tx_slab, &block, K_MSEC(I2S_TIMEOUT_MS));
	if (ret < 0) {
		printk("TX slab alloc failed: %d\n", ret);
		return ret;
	}

	fill_startup_pcm_block(block, FRAMES_PER_BLOCK);

	ret = i2s_write(i2s_dev, block, BLOCK_SIZE);
	if (ret == -ENOMSG) {
		k_mem_slab_free(&tx_slab, block);
		k_sleep(K_MSEC(2));
		return 0;
	}
	if (ret < 0) {
		printk("I2S write failed: %d\n", ret);
		k_mem_slab_free(&tx_slab, block);
	}

	return ret;
}

int main(void)
{
	const struct device *const i2s_dev = DEVICE_DT_GET(I2S_CODEC_TX);
	const struct device *const codec_dev = DEVICE_DT_GET(AUDIO_CODEC);
	const struct device *const i2c_dev = DEVICE_DT_GET(AUDIO_I2C);
	struct audio_codec_cfg codec_cfg = {0};
	struct i2s_config i2s_cfg = {0};
	audio_property_value_t volume = {.vol = 57};
	audio_property_value_t unmute = {.mute = false};
	int ret;

	printk("RA8P1 DA7212 startup PCM chime app on %s\n", CONFIG_BOARD_TARGET);

	if (!device_is_ready(i2s_dev)) {
		printk("I2S device %s is not ready\n", i2s_dev->name);
		return 0;
	}

	if (!device_is_ready(codec_dev)) {
		printk("Codec device %s is not ready\n", codec_dev->name);
		return 0;
	}

	if (!device_is_ready(i2c_dev)) {
		printk("I2C device %s is not ready\n", i2c_dev->name);
		return 0;
	}

	codec_cfg.dai_route = AUDIO_ROUTE_PLAYBACK;
	codec_cfg.dai_type = AUDIO_DAI_TYPE_I2S;
	codec_cfg.dai_cfg.i2s.word_size = BITS_PER_SAMPLE;
	codec_cfg.dai_cfg.i2s.channels = CHANNELS;
	codec_cfg.dai_cfg.i2s.format = I2S_FMT_DATA_FORMAT_I2S;
	codec_cfg.dai_cfg.i2s.options = I2S_OPT_FRAME_CLK_TARGET | I2S_OPT_BIT_CLK_TARGET;
	codec_cfg.dai_cfg.i2s.frame_clk_freq = SAMPLE_RATE_HZ;
	codec_cfg.dai_cfg.i2s.mem_slab = &tx_slab;
	codec_cfg.dai_cfg.i2s.block_size = BLOCK_SIZE;

	ret = audio_codec_configure(codec_dev, &codec_cfg);
	if (ret < 0) {
		printk("Codec configure failed: %d\n", ret);
		return 0;
	}

	(void)audio_codec_set_property(codec_dev, AUDIO_PROPERTY_OUTPUT_VOLUME,
					       AUDIO_CHANNEL_ALL, volume);
	(void)audio_codec_set_property(codec_dev, AUDIO_PROPERTY_OUTPUT_MUTE,
					       AUDIO_CHANNEL_ALL, unmute);

	ret = da7212_write_direct(i2c_dev, DA7212_CP_CTRL, 0xf9);
	if (ret < 0) {
		return 0;
	}
	ret = da7212_write_direct(i2c_dev, DA7212_LINE_GAIN, 0x3f);
	if (ret < 0) {
		return 0;
	}
	ret = da7212_write_direct(i2c_dev, DA7212_LINE_CTRL, 0xa8);
	if (ret < 0) {
		return 0;
	}
	ret = da7212_write_direct(i2c_dev, DA7212_SYSTEM_MODES_OUTPUT, 0xf9);
	if (ret < 0) {
		return 0;
	}
	ret = da7212_write_direct(i2c_dev, DA7212_CP_VOL_THRESHOLD1, 0x32);
	if (ret < 0) {
		return 0;
	}
	ret = da7212_write_direct(i2c_dev, DA7212_SYSTEM_STATUS, 0x00);
	if (ret < 0) {
		return 0;
	}

	printk("DA7212 playback register state before SYSTEM_ACTIVE\n");
	da7212_dump_playback_regs(i2c_dev);
	ret = da7212_write_direct(i2c_dev, DA7212_SYSTEM_ACTIVE, 0x01);
	if (ret < 0) {
		return 0;
	}
	k_sleep(K_MSEC(20));
	printk("DA7212 playback register state after SYSTEM_ACTIVE\n");
	da7212_dump_playback_regs(i2c_dev);

	i2s_cfg.word_size = BITS_PER_SAMPLE;
	i2s_cfg.channels = CHANNELS;
	i2s_cfg.format = I2S_FMT_DATA_FORMAT_I2S;
	i2s_cfg.options = I2S_OPT_BIT_CLK_CONTROLLER | I2S_OPT_FRAME_CLK_CONTROLLER;
	i2s_cfg.frame_clk_freq = SAMPLE_RATE_HZ;
	i2s_cfg.mem_slab = &tx_slab;
	i2s_cfg.block_size = BLOCK_SIZE;
	i2s_cfg.timeout = I2S_TIMEOUT_MS;

	ret = i2s_configure(i2s_dev, I2S_DIR_TX, &i2s_cfg);
	if (ret < 0) {
		printk("I2S configure failed: %d\n", ret);
		return 0;
	}

	for (int i = 0; i < 4; i++) {
		ret = queue_startup_pcm_block(i2s_dev);
		if (ret < 0) {
			return 0;
		}
	}

	ret = i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_START);
	if (ret < 0) {
		printk("I2S start failed: %d\n", ret);
		return 0;
	}

	printk("Playing startup PCM chime at %u Hz, %u-bit stereo\n",
	       SAMPLE_RATE_HZ, BITS_PER_SAMPLE);

	while (!startup_pcm_done()) {
		ret = queue_startup_pcm_block(i2s_dev);
		if (ret < 0) {
			(void)i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_DROP);
			k_sleep(K_SECONDS(1));
			return 0;
		}
	}

	ret = i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_DRAIN);
	if (ret < 0) {
		printk("I2S drain failed: %d\n", ret);
		(void)i2s_trigger(i2s_dev, I2S_DIR_TX, I2S_TRIGGER_DROP);
	}
	printk("Startup PCM chime complete\n");

	return 0;
}
