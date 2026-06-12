#pragma once

#include <stdint.h>
#include <types.h>

void kmem_init(void);
void *kmem_alloc(size_t size);
void kmem_free(void *mem);
void *kmem_alloc_align(size_t size, size_t align);
void kmem_free_align(void *mem);
