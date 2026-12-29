#pragma once
#include <stddef.h>
#include <stdint.h>
size_t heap_caps_get_largest_free_block(uint32_t caps);
void *heap_caps_malloc(size_t size, uint32_t caps);
void heap_caps_free(void *memory);
