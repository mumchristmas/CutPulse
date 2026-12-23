#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* One serial client. Never hold the storage lock across a socket call. */
enum wm_result { WM_OK, WM_FILE_BUSY, WM_MISSING, WM_STALE, WM_IO };
enum { WM_PAGE_SIZE = 8 };
typedef struct {
  unsigned id, bytes, frames, points, lost, sections;
  bool partial, example;
  char name[65], revision[32];
} wm_file_t;
typedef struct {
  wm_file_t files[WM_PAGE_SIZE];
  unsigned count, next, skipped, free_kib, volume_kib;
} wm_catalog_t;

enum wm_result wm_catalog(unsigned before, wm_catalog_t *page);
enum wm_result wm_export_open(unsigned id, const char *revision, unsigned *size);
bool wm_export_read(void *dst, size_t n);
void wm_export_close(void);
enum wm_result wm_remove(unsigned id, const char *revision);
