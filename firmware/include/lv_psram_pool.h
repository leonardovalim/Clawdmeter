#pragma once
// Pool principal do LVGL (LV_MEM_POOL_ALLOC) alocado na PSRAM.
//
// O pool builtin padrão (64 KB, array estático em RAM interna) estava com 81 %
// de uso logo no boot (medido pelo comando "status"): esgotar vira while(1) via
// LV_ASSERT_MALLOC e o watchdog reinicia. Aqui o pool passa a vir da PSRAM
// (160 KB) e libera os 64 KB de RAM interna que o array estático ocupava. Se a
// PSRAM falhar, cai pra RAM interna em vez de abortar no lv_init().
#include <stddef.h>
#include <esp_heap_caps.h>

static inline void* lv_psram_pool_alloc(size_t size) {
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_malloc(size, MALLOC_CAP_8BIT);
}
