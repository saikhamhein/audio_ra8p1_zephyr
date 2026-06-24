#ifndef FEEDBACK_H_
#define FEEDBACK_H_

#include <stdbool.h>

struct feedback_ctx;

struct feedback_ctx *feedback_init(void);
void feedback_process(struct feedback_ctx *ctx);
void feedback_start(struct feedback_ctx *ctx, int i2s_blocks_queued,
		    bool microframes);

#endif /* FEEDBACK_H_ */
