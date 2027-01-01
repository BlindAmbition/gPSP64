#ifndef N64SYS_H
#define N64SYS_H
#include "../../n64/sys.h"
#define data_cache_hit_writeback_invalidate(p, n) dcache_wbinv(p, n)
#define data_cache_hit_writeback(p, n)            dcache_wb(p, n)
#endif
