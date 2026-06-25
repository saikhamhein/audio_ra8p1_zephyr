#ifndef DEBUG_TRACE_H_
#define DEBUG_TRACE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_DBG_MAGIC 0x41554442U /* AUDB */
#define AUDIO_DBG_VERSION 2U
#define AUDIO_DBG_EVENT_COUNT 512U

enum audio_dbg_event_id {
	AUDIO_DBG_EVT_BOOT = 1,
	AUDIO_DBG_EVT_TERMINAL = 2,
	AUDIO_DBG_EVT_USB_ALLOC_FAIL = 3,
	AUDIO_DBG_EVT_USB_RX_DISABLED = 4,
	AUDIO_DBG_EVT_USB_RX_ZERO = 5,
	AUDIO_DBG_EVT_I2S_ALLOC_FAIL = 6,
	AUDIO_DBG_EVT_I2S_WRITE_FAIL = 7,
	AUDIO_DBG_EVT_I2S_START_FAIL = 8,
	AUDIO_DBG_EVT_I2S_PREPARE = 9,
	AUDIO_DBG_EVT_I2S_STARTED = 10,
	AUDIO_DBG_EVT_I2S_DROP = 11,
	AUDIO_DBG_EVT_I2S_QUEUE_FULL = 12,
	AUDIO_DBG_EVT_I2S_BACKPRESSURE = 13,
};

struct audio_dbg_event {
	uint32_t t_ms;
	uint16_t id;
	int16_t arg0;
	int32_t arg1;
	int32_t arg2;
};

struct audio_dbg_state {
	uint32_t magic;
	uint32_t version;
	uint32_t event_head;
	uint32_t event_count;
	uint32_t uptime_ms;

	uint32_t enabled;
	uint32_t i2s_started;
	uint32_t microframes;

	uint32_t terminal_enable_count;
	uint32_t terminal_disable_count;
	uint32_t sof_count;
	uint32_t feedback_cb_count;

	uint32_t recv_buf_req_count;
	uint32_t recv_buf_grant_count;
	uint32_t recv_buf_alloc_fail_count;
	uint32_t last_recv_req_size;

	uint32_t data_recv_count;
	uint32_t data_bytes;
	uint32_t zero_data_count;
	uint32_t disabled_data_count;
	uint32_t dropped_bytes;
	uint32_t last_rx_size;
	uint32_t min_rx_size;
	uint32_t max_rx_size;
	uint32_t last_rx_ms;

	uint32_t i2s_accum_alloc_fail_count;
	uint32_t i2s_write_ok_count;
	uint32_t i2s_write_fail_count;
	uint32_t i2s_queue_full_count;
	uint32_t i2s_backpressure_count;
	int32_t last_i2s_write_ret;
	uint32_t last_i2s_write_ms;

	uint32_t i2s_start_ok_count;
	uint32_t i2s_start_fail_count;
	int32_t last_i2s_start_ret;
	uint32_t last_i2s_start_ms;

	uint32_t i2s_prepare_count;
	uint32_t i2s_prepare_fail_count;
	int32_t last_i2s_prepare_ret;

	uint32_t i2s_drop_count;
	uint32_t last_blocks_queued;
	uint32_t last_accum_offset;
	uint32_t last_i2s_free_blocks;
	uint32_t last_usb_free_blocks;

	int32_t feedback_level;
	uint32_t feedback_value;
	uint32_t feedback_nominal;
	uint32_t feedback_running;

	uint32_t debug_print_count;
	uint32_t last_debug_print_ms;

	struct audio_dbg_event events[AUDIO_DBG_EVENT_COUNT];
};

extern volatile struct audio_dbg_state audio_dbg;

void audio_dbg_init(void);
void audio_dbg_event(uint16_t id, int16_t arg0, int32_t arg1, int32_t arg2);

static inline void audio_dbg_set_stream_flags(bool enabled, bool started,
					     bool microframes)
{
	audio_dbg.enabled = enabled ? 1U : 0U;
	audio_dbg.i2s_started = started ? 1U : 0U;
	audio_dbg.microframes = microframes ? 1U : 0U;
}

#endif /* DEBUG_TRACE_H_ */
