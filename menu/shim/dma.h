#ifndef DMA_H
#define DMA_H
#include "../../n64/sys.h"
#define io_read(a)      cart_word(a)
#define io_write(a, v)  cart_word_write(a, v)
#define dma_wait()      cart_wait()
static inline void dma_read_raw_async(void *dram, uint32_t cart, uint32_t len) { cart_start(dram, cart, len); }
static inline void dma_write_raw_async(const void *dram, uint32_t cart, uint32_t len) { cart_write(dram, cart, len); }
#endif
