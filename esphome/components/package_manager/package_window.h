#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PACKAGE_WINDOW_MAGIC 0x574b5047u

typedef struct {
  const char *name;
  void *address;
} package_window_export_t;

typedef struct {
  uint32_t magic;
  uint32_t abi_version;
  uint32_t (*init)(const void *host);
  uint32_t (*stop)(void);
  void (*deinit)(void);
  void (*const *init_start)(void);
  void (*const *init_end)(void);
  const package_window_export_t *exports;
  uint32_t export_count;
} package_window_t;

#ifdef __cplusplus
}
#endif
