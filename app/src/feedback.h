#ifndef FEEDBACK_H_
#define FEEDBACK_H_

#include <stdbool.h>
#include <stdint.h>

#define SAMPLE_RATE 48000
#define SAMPLES_PER_SOF 48

struct feedback_ctx *feedback_init(void);
void feedback_reset_ctx(struct feedback_ctx *ctx, bool microframes);
void feedback_process(struct feedback_ctx *ctx);
void feedback_start(struct feedback_ctx *ctx, int i2s_blocks_queued,
		    bool microframes);
uint32_t feedback_value(struct feedback_ctx *ctx);

#endif /* FEEDBACK_H_ */
