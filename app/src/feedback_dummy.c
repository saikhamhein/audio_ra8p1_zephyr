#include <zephyr/kernel.h>
#include "feedback.h"

struct feedback_ctx {
	bool microframes;
};

static struct feedback_ctx dummy_ctx;

struct feedback_ctx *feedback_init(void)
{
	dummy_ctx.microframes = false;
	return &dummy_ctx;
}

void feedback_process(struct feedback_ctx *ctx)
{
	ARG_UNUSED(ctx);
}

void feedback_start(struct feedback_ctx *ctx, int i2s_blocks_queued,
		    bool microframes)
{
	ARG_UNUSED(i2s_blocks_queued);
	feedback_reset_ctx(ctx, microframes);
}

void feedback_reset_ctx(struct feedback_ctx *ctx, bool microframes)
{
	if (ctx) {
		ctx->microframes = microframes;
	}
}

void feedback_recv(struct feedback_ctx *ctx, uint16_t samples)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(samples);
}

void feedback_update_buffer(struct feedback_ctx *ctx, int32_t buffered_samples,
			    bool microframes, bool running)
{
	ARG_UNUSED(buffered_samples);
	ARG_UNUSED(running);
	feedback_reset_ctx(ctx, microframes);
}

uint32_t feedback_value(struct feedback_ctx *ctx)
{
	if (ctx && ctx->microframes) {
		return 6U << 16;
	}

	return 48U << 14;
}

void feedback_debug_snapshot(struct feedback_ctx *ctx, int32_t *buf_level,
			     uint32_t *fb_value, uint32_t *nominal, bool *running)
{
	uint32_t value = feedback_value(ctx);

	if (buf_level) {
		*buf_level = 0;
	}
	if (fb_value) {
		*fb_value = value;
	}
	if (nominal) {
		*nominal = value;
	}
	if (running) {
		*running = false;
	}
}
