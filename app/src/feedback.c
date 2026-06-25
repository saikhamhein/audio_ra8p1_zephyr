/*
 * Buffer-level USB audio feedback controller for RA8P1.
 *
 * The USB host and the RA8P1 I2S clock are separate clock domains. This
 * controller reports the rate the device wants from the host and nudges that
 * rate based on measured I2S buffer fill.
 */

#include <zephyr/kernel.h>
#include <stdint.h>
#include <string.h>
#include "feedback.h"

#define SAMPLE_RATE_HZ        48000U
#define I2S_FRAMES_PER_BLOCK  480U
#define TARGET_BUF_SAMPLES    (12 * I2S_FRAMES_PER_BLOCK)
#define MAX_BUF_SAMPLES       (64 * I2S_FRAMES_PER_BLOCK)

#define FS_SAMPLES_PER_SOF    48
#define HS_SAMPLES_PER_SOF    6

#define NOMINAL_FS_Q10_14 \
	((uint32_t)((uint64_t)SAMPLE_RATE_HZ * 16384U / 1000U))
#define NOMINAL_HS_Q16_16 \
	((uint32_t)((uint64_t)SAMPLE_RATE_HZ * 65536U / 8000U))

/* One feedback LSB per sample error keeps steady-state adjustments gentle. */
#define KP                    1

struct feedback_ctx {
	uint32_t nominal;
	int32_t fb_value;
	int32_t buf_level;
	bool microframes;
	bool running;
};

static struct feedback_ctx ctx_instance;

static uint32_t nominal_feedback(bool microframes)
{
	return microframes ? NOMINAL_HS_Q16_16 : NOMINAL_FS_Q10_14;
}

static void feedback_recalculate(struct feedback_ctx *ctx)
{
	int32_t correction;
	int32_t error;
	int32_t limit;

	if (!ctx) {
		return;
	}

	if (!ctx->running) {
		ctx->fb_value = (int32_t)ctx->nominal;
		return;
	}

	error = TARGET_BUF_SAMPLES - ctx->buf_level;
	correction = KP * error;
	limit = (int32_t)(ctx->nominal / 20U);
	correction = CLAMP(correction, -limit, limit);
	ctx->fb_value = (int32_t)ctx->nominal + correction;

	if (ctx->fb_value < 0) {
		ctx->fb_value = 0;
	}
}

struct feedback_ctx *feedback_init(void)
{
	struct feedback_ctx *ctx = &ctx_instance;

	memset(ctx, 0, sizeof(*ctx));
	ctx->nominal = nominal_feedback(false);
	ctx->fb_value = (int32_t)ctx->nominal;
	return ctx;
}

void feedback_reset_ctx(struct feedback_ctx *ctx, bool microframes)
{
	if (!ctx) {
		return;
	}

	ctx->microframes = microframes;
	ctx->nominal = nominal_feedback(microframes);
	ctx->fb_value = (int32_t)ctx->nominal;
	ctx->buf_level = 0;
	ctx->running = false;
}

void feedback_start(struct feedback_ctx *ctx, int i2s_blocks_queued,
		    bool microframes)
{
	int32_t queued_samples = i2s_blocks_queued * I2S_FRAMES_PER_BLOCK;

	if (!ctx) {
		return;
	}

	ctx->microframes = microframes;
	ctx->nominal = nominal_feedback(microframes);
	ctx->buf_level = CLAMP(queued_samples, 0, MAX_BUF_SAMPLES);
	ctx->running = true;
	feedback_recalculate(ctx);
}

void feedback_recv(struct feedback_ctx *ctx, uint16_t samples)
{
	if (!ctx) {
		return;
	}

	ctx->buf_level += samples;
	if (ctx->buf_level > MAX_BUF_SAMPLES) {
		ctx->buf_level = MAX_BUF_SAMPLES;
	}
}

void feedback_process(struct feedback_ctx *ctx)
{
	int32_t consumed;

	if (!ctx || !ctx->running) {
		return;
	}

	consumed = ctx->microframes ? HS_SAMPLES_PER_SOF : FS_SAMPLES_PER_SOF;
	ctx->buf_level -= consumed;
	if (ctx->buf_level < -TARGET_BUF_SAMPLES) {
		ctx->buf_level = -TARGET_BUF_SAMPLES;
	}

	feedback_recalculate(ctx);
}

void feedback_update_buffer(struct feedback_ctx *ctx, int32_t buffered_samples,
			    bool microframes, bool running)
{
	if (!ctx) {
		return;
	}

	ctx->microframes = microframes;
	ctx->nominal = nominal_feedback(microframes);
	ctx->buf_level = CLAMP(buffered_samples, 0, MAX_BUF_SAMPLES);
	ctx->running = running;
	feedback_recalculate(ctx);
}

uint32_t feedback_value(struct feedback_ctx *ctx)
{
	if (!ctx) {
		return NOMINAL_FS_Q10_14;
	}

	return (uint32_t)ctx->fb_value;
}

void feedback_debug_snapshot(struct feedback_ctx *ctx, int32_t *buf_level,
			     uint32_t *fb_value, uint32_t *nominal, bool *running)
{
	if (!ctx) {
		if (buf_level) {
			*buf_level = 0;
		}
		if (fb_value) {
			*fb_value = NOMINAL_FS_Q10_14;
		}
		if (nominal) {
			*nominal = NOMINAL_FS_Q10_14;
		}
		if (running) {
			*running = false;
		}
		return;
	}

	if (buf_level) {
		*buf_level = ctx->buf_level;
	}
	if (fb_value) {
		*fb_value = (uint32_t)ctx->fb_value;
	}
	if (nominal) {
		*nominal = ctx->nominal;
	}
	if (running) {
		*running = ctx->running;
	}
}
