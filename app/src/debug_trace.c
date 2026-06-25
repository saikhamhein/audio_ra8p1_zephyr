#include <zephyr/kernel.h>
#include <string.h>
#include "debug_trace.h"

volatile struct audio_dbg_state audio_dbg = {
	.magic = AUDIO_DBG_MAGIC,
	.version = AUDIO_DBG_VERSION,
	.min_rx_size = UINT32_MAX,
};

void audio_dbg_init(void)
{
	memset((void *)&audio_dbg, 0, sizeof(audio_dbg));
	audio_dbg.magic = AUDIO_DBG_MAGIC;
	audio_dbg.version = AUDIO_DBG_VERSION;
	audio_dbg.min_rx_size = UINT32_MAX;
	audio_dbg_event(AUDIO_DBG_EVT_BOOT, 0, 0, 0);
}

void audio_dbg_event(uint16_t id, int16_t arg0, int32_t arg1, int32_t arg2)
{
	uint32_t idx = audio_dbg.event_head & (AUDIO_DBG_EVENT_COUNT - 1U);

	audio_dbg.events[idx].t_ms = k_uptime_get_32();
	audio_dbg.events[idx].id = id;
	audio_dbg.events[idx].arg0 = arg0;
	audio_dbg.events[idx].arg1 = arg1;
	audio_dbg.events[idx].arg2 = arg2;
	audio_dbg.event_head++;
	if (audio_dbg.event_count < AUDIO_DBG_EVENT_COUNT) {
		audio_dbg.event_count++;
	}
}
