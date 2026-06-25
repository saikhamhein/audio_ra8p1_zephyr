#ifndef FEEDBACK_H_
#define FEEDBACK_H_

#include <stdbool.h>
#include <stdint.h>

struct feedback_ctx;

struct feedback_ctx *feedback_init(void);
void feedback_reset_ctx(struct feedback_ctx *ctx, bool microframes);
void feedback_process(struct feedback_ctx *ctx);
void feedback_start(struct feedback_ctx *ctx, int i2s_blocks_queued,
		    bool microframes);
void feedback_recv(struct feedback_ctx *ctx, uint16_t samples);
void feedback_update_buffer(struct feedback_ctx *ctx, int32_t buffered_samples,
			    bool microframes, bool running);
uint32_t feedback_value(struct feedback_ctx *ctx);
void feedback_debug_snapshot(struct feedback_ctx *ctx, int32_t *buf_level,
			     uint32_t *fb_value, uint32_t *nominal, bool *running);

#endif /* FEEDBACK_H_ */
