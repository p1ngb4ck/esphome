#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lvgl.h"

static const char *const TAG = "lvgl";

unsigned esphome_lv_cap_bits = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

const lv_font_t *esphome_lv_default_font = NULL;

lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }

void lv_mem_init(void) {}

void lv_mem_deinit(void) {}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p) {
  multi_heap_info_t heap_info;
  heap_caps_get_info(&heap_info, esphome_lv_cap_bits);
  mon_p->total_size = heap_info.total_allocated_bytes + heap_info.total_free_bytes;
  mon_p->free_size = heap_info.total_free_bytes;
  mon_p->max_used = heap_info.total_allocated_bytes;
  mon_p->free_biggest_size = heap_info.largest_free_block;
  mon_p->used_cnt = heap_info.allocated_blocks;
  mon_p->free_cnt = heap_info.free_blocks;
  mon_p->used_pct = heap_info.allocated_blocks * 100 / (heap_info.allocated_blocks + heap_info.free_blocks);
  mon_p->frag_pct = 0;
}

void *lv_malloc_core(size_t size) {
  void *ptr = heap_caps_malloc(size, esphome_lv_cap_bits);
  if (ptr == NULL)
    ptr = heap_caps_malloc(size, MALLOC_CAP_8BIT);
  if (ptr == NULL)
    ESP_LOGE(TAG, "Failed to allocate %u bytes", (unsigned) size);
  return ptr;
}

void lv_free_core(void *ptr) {
  if (ptr != NULL)
    heap_caps_free(ptr);
}

void *lv_realloc_core(void *ptr, size_t size) {
  void *grown = heap_caps_realloc(ptr, size, esphome_lv_cap_bits);
  if (grown == NULL)
    grown = heap_caps_realloc(ptr, size, MALLOC_CAP_8BIT);
  return grown;
}
