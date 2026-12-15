// The microSD card (FAT, mounted at /sdcard through the BSP).
//
// Mounted at boot if a card is in. Apps call storage_ready() before using it:
// that retries the mount, so a card inserted later is picked up. The card is
// never formatted.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_ROOT "/sdcard"

void storage_init(void);
bool storage_ready(void);   // mounted, mounting now if needed (may take a moment)
bool storage_mounted(void); // mounted right now; never blocks
bool storage_space(uint64_t *total_bytes, uint64_t *free_bytes);
const char *storage_card_name(void); // e.g. "SD64G", "" if none

// Creates a folder (and its parents) under the card; true if it exists after.
bool storage_mkdirs(const char *path);

// "1.2 MB" style
void storage_format_size(uint64_t bytes, char *buf, int size);

#ifdef __cplusplus
}
#endif
