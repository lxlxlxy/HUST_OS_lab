#ifndef _PMM_H_
#define _PMM_H_

#include "util/types.h"

// Initialize phisical memeory manager
void pmm_init();
// Allocate a free phisical page
void* alloc_page();
// Free an allocated page
void free_page(void* pa);
// Increase reference count of a physical page.
void page_ref_inc(void* pa);
// Query reference count of a physical page.
uint16 page_ref_count(void* pa);

#endif
