#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>
#include <stdint.h>

#define ALIGNMENT 16
#define ALIGN_UP(x)   (((x) + (ALIGNMENT - 1)) & ~((size_t)ALIGNMENT - 1))
#define ALIGN_DOWN(x) ((x) & ~((size_t)ALIGNMENT - 1))

typedef enum {
    ALLOC_BEST_FIT = 0,
    ALLOC_MCKUSICK = 1
} AllocatorType;

typedef struct Allocator Allocator;

typedef struct AllocatorStats {
    AllocatorType type;
    size_t total_memory;          /* Весь выровненный пул, байт */
    size_t metadata_bytes;        /* Накладные расходы на структуры аллокатора */
    size_t payload_bytes;         /* Текущий занятый объём (слоты/блоки с выравниванием) */
    size_t max_payload_bytes;     /* Пиковый занятый объём */
    size_t free_payload_bytes;    /* Текущий свободный объём */
    size_t largest_free_block;    /* Максимальный непрерывный свободный блок */
    size_t free_block_count;      /* Число свободных блоков/страниц */
    size_t alloc_ops;             /* Число успешных выделений */
    size_t free_ops;              /* Число фактических освобождений */
    size_t failed_alloc_ops;      /* Число отказов (OOM) */
} AllocatorStats;

/* Интерфейс оставлен совместимым с вариантом ученика */
Allocator *createMemoryAllocator(void *realMemory, size_t memory_size,
                                 AllocatorType type);
void *alloc(Allocator *allocator, size_t block_size);
void *allocator_free(Allocator *allocator, void *block);
void get_allocator_stats(const Allocator *allocator, AllocatorStats *out);
const char *allocator_type_name(AllocatorType type);

#endif