#include "common.h"
#include <string.h>
#include <stdint.h>

#define MIN_PAYLOAD 16

/* Best-Fit */

typedef struct BestFitHeader {
    size_t size;                    /* Размер payload */
    int is_free;                    /* 1 — свободен, 0 — занят */
    struct BestFitHeader *prev_free;
    struct BestFitHeader *next_free;
} BestFitHeader;

typedef struct BestFitFooter {
    size_t size;                    /* Дублирует payload для O(1) доступа к левому соседу */
    size_t _pad;
} BestFitFooter;

typedef struct {
    BestFitHeader *free_head;
    BestFitHeader *first_block;
    char *pool_end;
} BestFitState;

/* McKusick-Karel */
#define MCK_PAGE_SIZE           4096u
#define MCK_NUM_BUCKETS         8
#define MCK_MAX_BUCKET_PAYLOAD  2048u

static const size_t MCK_BUCKET_SIZES[MCK_NUM_BUCKETS] = {
    16, 32, 64, 128, 256, 512, 1024, 2048
};

enum {
    MCK_PAGE_FREE = -1,
    MCK_PAGE_LARGE_HEAD = -2,
    MCK_PAGE_LARGE_CONT = -3
};

typedef struct McKFreeNode {
    struct McKFreeNode *next;
} McKFreeNode;

typedef struct McKPageMeta {
    int state;        /* 0..MCK_NUM_BUCKETS-1 для малых страниц, либо MCK_PAGE_* */
    uint32_t span;    /* Число страниц (для LARGE_HEAD) */
} McKPageMeta;

typedef struct {
    McKFreeNode *buckets[MCK_NUM_BUCKETS];
    McKPageMeta *page_meta;
    char *pages_start;
    size_t num_pages;
    size_t free_pages;
} McKusickState;

/* Общий дескриптор */

struct Allocator {
    AllocatorType type;
    void *real_memory;
    size_t total_size;
    size_t metadata_bytes;
    size_t current_payload_bytes;
    size_t max_payload_bytes;
    size_t alloc_ops;
    size_t free_ops;
    size_t failed_alloc_ops;

    union {
        BestFitState best_fit;
        McKusickState mckusick;
    } state;
};

/* Вспомогательные Best-Fit */

static BestFitFooter *bf_footer(BestFitHeader *h) {
    return (BestFitFooter *)((char *)h + sizeof(BestFitHeader) + h->size);
}

static BestFitHeader *bf_next_phys(BestFitHeader *h) {
    return (BestFitHeader *)((char *)bf_footer(h) + sizeof(BestFitFooter));
}

static BestFitHeader *bf_prev_phys(BestFitHeader *h, BestFitHeader *first) {
    if (h <= first) return NULL;
    BestFitFooter *f = (BestFitFooter *)((char *)h - sizeof(BestFitFooter));
    return (BestFitHeader *)((char *)h - sizeof(BestFitFooter) - f->size - sizeof(BestFitHeader));
}

static void bf_list_add(BestFitState *s, BestFitHeader *h) {
    h->prev_free = NULL;
    h->next_free = s->free_head;
    if (s->free_head) s->free_head->prev_free = h;
    s->free_head = h;
}

static void bf_list_remove(BestFitState *s, BestFitHeader *h) {
    if (h->prev_free) h->prev_free->next_free = h->next_free;
    else s->free_head = h->next_free;
    if (h->next_free) h->next_free->prev_free = h->prev_free;
    h->prev_free = h->next_free = NULL;
}

/* Вспомогательные McKusick */

static int mck_bucket_index(size_t req) {
    for (int i = 0; i < MCK_NUM_BUCKETS; i++) {
        if (MCK_BUCKET_SIZES[i] >= req) return i;
    }
    return -1;
}

static size_t mck_alloc_pages(McKusickState *s, size_t count) {
    if (count == 0 || count > s->free_pages) return s->num_pages;

    size_t run = 0;
    for (size_t i = 0; i < s->num_pages; i++) {
        if (s->page_meta[i].state == MCK_PAGE_FREE) {
            run++;
            if (run == count) {
                size_t start = i + 1 - count;
                s->free_pages -= count;
                return start;
            }
        } else {
            run = 0;
        }
    }
    return s->num_pages;
}

static int mck_refill_bucket(McKusickState *s, int b) {
    size_t pg = mck_alloc_pages(s, 1);
    if (pg >= s->num_pages) return 0;

    size_t slot_size = MCK_BUCKET_SIZES[b];
    size_t slots = MCK_PAGE_SIZE / slot_size;
    char *base = s->pages_start + pg * MCK_PAGE_SIZE;

    s->page_meta[pg].state = b;
    s->page_meta[pg].span = 1;

    /* Нарезаем страницу на равные слоты и добавляем их в список бакета */
    McKFreeNode *head = NULL;
    for (size_t i = slots; i > 0; i--) {
        McKFreeNode *node = (McKFreeNode *)(base + (i - 1) * slot_size);
        node->next = head;
        head = node;
    }
    s->buckets[b] = head;
    return 1;
}

/* Инициализация */

Allocator *createMemoryAllocator(void *realMemory, size_t memory_size,
                                 AllocatorType type) {
    if (!realMemory || memory_size < 512) return NULL;

    uintptr_t raw = (uintptr_t)realMemory;
    uintptr_t aligned = ALIGN_UP(raw);
    size_t shift = (size_t)(aligned - raw);
    if (memory_size <= shift + sizeof(Allocator) + 128) return NULL;

    Allocator *a = (Allocator *)aligned;
    memset(a, 0, sizeof(*a));
    a->type = type;
    a->real_memory = realMemory;

    size_t usable = ALIGN_DOWN(memory_size - shift);
    a->total_size = usable;

    char *after_desc = (char *)aligned + ALIGN_UP(sizeof(Allocator));
    char *pool_end = (char *)aligned + usable;

    if (type == ALLOC_BEST_FIT) {
        size_t min_needed = sizeof(BestFitHeader) + MIN_PAYLOAD + sizeof(BestFitFooter);
        if ((size_t)(pool_end - after_desc) < min_needed) return NULL;

        BestFitHeader *h = (BestFitHeader *)after_desc;
        h->size = ALIGN_DOWN((size_t)(pool_end - after_desc) - sizeof(BestFitHeader) - sizeof(BestFitFooter));
        h->is_free = 1;
        h->_pad = 0;
        h->prev_free = h->next_free = NULL;
        bf_footer(h)->size = h->size;
        bf_footer(h)->_pad = 0;

        a->state.best_fit.free_head = h;
        a->state.best_fit.first_block = h;
        a->state.best_fit.pool_end = (char *)h + sizeof(BestFitHeader) + h->size + sizeof(BestFitFooter);
        a->metadata_bytes = (size_t)(after_desc - (char *)a) + sizeof(BestFitHeader) + sizeof(BestFitFooter);
        return a;
    }

    if (type == ALLOC_MCKUSICK) {
        size_t rem = (size_t)(pool_end - after_desc);
        /* Оцениваем число страниц с учётом таблицы дескрипторов */
        size_t max_pages = rem / (MCK_PAGE_SIZE + sizeof(McKPageMeta));
        if (max_pages == 0) return NULL;

        McKPageMeta *meta = (McKPageMeta *)after_desc;
        uintptr_t pages_raw = (uintptr_t)(after_desc + max_pages * sizeof(McKPageMeta));
        /* Выравниваем начало страниц по границе MCK_PAGE_SIZE */
        uintptr_t pages_aligned = (pages_raw + (MCK_PAGE_SIZE - 1)) & ~((uintptr_t)MCK_PAGE_SIZE - 1);
        if ((char *)pages_aligned >= pool_end) return NULL;

        size_t actual_pages = (size_t)(pool_end - (char *)pages_aligned) / MCK_PAGE_SIZE;
        if (actual_pages == 0) return NULL;
        if (actual_pages > max_pages) actual_pages = max_pages;

        for (size_t i = 0; i < actual_pages; i++) {
            meta[i].state = MCK_PAGE_FREE;
            meta[i].span = 0;
        }

        a->state.mckusick.page_meta = meta;
        a->state.mckusick.pages_start = (char *)pages_aligned;
        a->state.mckusick.num_pages = actual_pages;
        a->state.mckusick.free_pages = actual_pages;
        a->metadata_bytes = (size_t)((char *)pages_aligned - (char *)a);
        return a;
    }

    return NULL;
}

/* Best-Fit alloc/free */

static void *bf_alloc(Allocator *a, size_t block_size) {
    if (block_size == 0) return NULL;
    if (block_size > SIZE_MAX - (ALIGNMENT - 1)) {
        a->failed_alloc_ops++;
        return NULL;
    }

    BestFitState *s = &a->state.best_fit;
    size_t req = ALIGN_UP(block_size);
    if (req < MIN_PAYLOAD) req = MIN_PAYLOAD;

    BestFitHeader *best = NULL;
    for (BestFitHeader *cur = s->free_head; cur; cur = cur->next_free) {
        if (cur->size >= req) {
            if (!best || cur->size < best->size) {
                best = cur;
                if (best->size == req) break; /* Идеальное совпадение */
            }
        }
    }

    if (!best) {
        a->failed_alloc_ops++;
        return NULL;
    }

    bf_list_remove(s, best);

    size_t split_overhead = sizeof(BestFitHeader) + sizeof(BestFitFooter);
    if (best->size >= req + split_overhead + MIN_PAYLOAD) {
        size_t old_size = best->size;
        BestFitHeader *rem = (BestFitHeader *)((char *)best + sizeof(BestFitHeader) + req + sizeof(BestFitFooter));
        rem->size = old_size - req - split_overhead;
        rem->is_free = 1;
        rem->_pad = 0;
        rem->prev_free = rem->next_free = NULL;
        bf_footer(rem)->size = rem->size;
        bf_footer(rem)->_pad = 0;
        bf_list_add(s, rem);

        best->size = req;
        bf_footer(best)->size = req;
        bf_footer(best)->_pad = 0;
        a->metadata_bytes += split_overhead;
    }

    best->is_free = 0;
    a->current_payload_bytes += best->size;
    if (a->current_payload_bytes > a->max_payload_bytes) {
        a->max_payload_bytes = a->current_payload_bytes;
    }
    a->alloc_ops++;
    return (void *)((char *)best + sizeof(BestFitHeader));
}

static void *bf_free(Allocator *a, void *block) {
    if (!block) return NULL;
    BestFitState *s = &a->state.best_fit;

    char *p = (char *)block;
    if (p < (char *)s->first_block + sizeof(BestFitHeader) || p >= s->pool_end) {
        return NULL;
    }

    BestFitHeader *h = (BestFitHeader *)(p - sizeof(BestFitHeader));
    if (h->is_free) return NULL; /* Защита от double-free */

    h->is_free = 1;
    a->current_payload_bytes -= h->size;

    size_t overhead = sizeof(BestFitHeader) + sizeof(BestFitFooter);

    /* Слияние с правым соседом */
    BestFitHeader *nxt = bf_next_phys(h);
    if ((char *)nxt < s->pool_end && nxt->is_free) {
        bf_list_remove(s, nxt);
        h->size += overhead + nxt->size;
        bf_footer(h)->size = h->size;
        a->metadata_bytes -= overhead;
    }

    /* Слияние с левым соседом */
    BestFitHeader *prv = bf_prev_phys(h, s->first_block);
    if (prv && prv->is_free) {
        bf_list_remove(s, prv);
        prv->size += overhead + h->size;
        bf_footer(prv)->size = prv->size;
        a->metadata_bytes -= overhead;
        h = prv;
    }

    bf_list_add(s, h);
    a->free_ops++;
    return NULL;
}

/* McKusick-Karel alloc/free */

static void *mck_alloc(Allocator *a, size_t block_size) {
    if (block_size == 0) return NULL;
    if (block_size > SIZE_MAX - (ALIGNMENT - 1)) {
        a->failed_alloc_ops++;
        return NULL;
    }

    McKusickState *s = &a->state.mckusick;
    size_t req = ALIGN_UP(block_size);
    if (req < MIN_PAYLOAD) req = MIN_PAYLOAD;

    if (req <= MCK_MAX_BUCKET_PAYLOAD) {
        int b = mck_bucket_index(req);
        if (!s->buckets[b]) {
            if (!mck_refill_bucket(s, b)) {
                a->failed_alloc_ops++;
                return NULL;
            }
        }
        McKFreeNode *node = s->buckets[b];
        s->buckets[b] = node->next;

        size_t granted = MCK_BUCKET_SIZES[b];
        a->current_payload_bytes += granted;
        if (a->current_payload_bytes > a->max_payload_bytes) {
            a->max_payload_bytes = a->current_payload_bytes;
        }
        a->alloc_ops++;
        return (void *)node;
    }

    /* Крупный запрос: выделяем целое число непрерывных страниц */
    size_t n_pages = (req + MCK_PAGE_SIZE - 1) / MCK_PAGE_SIZE;
    size_t pg = mck_alloc_pages(s, n_pages);
    if (pg >= s->num_pages) {
        a->failed_alloc_ops++;
        return NULL;
    }

    s->page_meta[pg].state = MCK_PAGE_LARGE_HEAD;
    s->page_meta[pg].span = (uint32_t)n_pages;
    for (size_t i = 1; i < n_pages; i++) {
        s->page_meta[pg + i].state = MCK_PAGE_LARGE_CONT;
        s->page_meta[pg + i].span = 0;
    }

    size_t granted = n_pages * MCK_PAGE_SIZE;
    a->current_payload_bytes += granted;
    if (a->current_payload_bytes > a->max_payload_bytes) {
        a->max_payload_bytes = a->current_payload_bytes;
    }
    a->alloc_ops++;
    return (void *)(s->pages_start + pg * MCK_PAGE_SIZE);
}

static void *mck_free(Allocator *a, void *block) {
    if (!block) return NULL;
    McKusickState *s = &a->state.mckusick;
    char *p = (char *)block;
    char *pages_end = s->pages_start + s->num_pages * MCK_PAGE_SIZE;

    if (p < s->pages_start || p >= pages_end) return NULL;

    size_t offset = (size_t)(p - s->pages_start);
    size_t pg = offset / MCK_PAGE_SIZE;
    int st = s->page_meta[pg].state;

    if (st >= 0 && st < MCK_NUM_BUCKETS) {
        /* Малый слот: проверяем выравнивание внутри страницы */
        size_t slot_size = MCK_BUCKET_SIZES[st];
        if ((offset % slot_size) != 0) return NULL;

        McKFreeNode *node = (McKFreeNode *)p;
        node->next = s->buckets[st];
        s->buckets[st] = node;

        a->current_payload_bytes -= slot_size;
        a->free_ops++;
        return NULL;
    }

    if (st == MCK_PAGE_LARGE_HEAD) {
        if ((offset % MCK_PAGE_SIZE) != 0) return NULL;
        size_t n_pages = s->page_meta[pg].span;
        for (size_t i = 0; i < n_pages; i++) {
            s->page_meta[pg + i].state = MCK_PAGE_FREE;
            s->page_meta[pg + i].span = 0;
        }
        s->free_pages += n_pages;
        a->current_payload_bytes -= n_pages * MCK_PAGE_SIZE;
        a->free_ops++;
        return NULL;
    }

    return NULL;
}

/* Публичные функции */

void *alloc(Allocator *a, size_t block_size) {
    if (!a) return NULL;
    return (a->type == ALLOC_BEST_FIT) ? bf_alloc(a, block_size) : mck_alloc(a, block_size);
}

void *allocator_free(Allocator *a, void *block) {
    if (!a) return NULL;
    return (a->type == ALLOC_BEST_FIT) ? bf_free(a, block) : mck_free(a, block);
}

void get_allocator_stats(const Allocator *a, AllocatorStats *out) {
    memset(out, 0, sizeof(*out));
    if (!a) return;

    out->type = a->type;
    out->total_memory = a->total_size;
    out->metadata_bytes = a->metadata_bytes;
    out->payload_bytes = a->current_payload_bytes;
    out->max_payload_bytes = a->max_payload_bytes;
    out->alloc_ops = a->alloc_ops;
    out->free_ops = a->free_ops;
    out->failed_alloc_ops = a->failed_alloc_ops;

    if (a->type == ALLOC_BEST_FIT) {
        const BestFitState *s = &a->state.best_fit;
        for (BestFitHeader *cur = s->free_head; cur; cur = cur->next_free) {
            out->free_payload_bytes += cur->size;
            out->free_block_count++;
            if (cur->size > out->largest_free_block) {
                out->largest_free_block = cur->size;
            }
        }
    } else {
        const McKusickState *s = &a->state.mckusick;
        /* Считаем свободные слоты в бакетах + свободные страницы */
        size_t bucket_free_bytes = 0;
        for (int b = 0; b < MCK_NUM_BUCKETS; b++) {
            for (McKFreeNode *n = s->buckets[b]; n; n = n->next) {
                bucket_free_bytes += MCK_BUCKET_SIZES[b];
                out->free_block_count++;
                if (MCK_BUCKET_SIZES[b] > out->largest_free_block) {
                    out->largest_free_block = MCK_BUCKET_SIZES[b];
                }
            }
        }
        size_t run = 0;
        size_t max_run = 0;
        for (size_t i = 0; i < s->num_pages; i++) {
            if (s->page_meta[i].state == MCK_PAGE_FREE) {
                run++;
                if (run > max_run) max_run = run;
            } else if (run > 0) {
                out->free_block_count++;
                run = 0;
            }
        }
        if (run > 0) out->free_block_count++;

        size_t max_run_bytes = max_run * MCK_PAGE_SIZE;
        if (max_run_bytes > out->largest_free_block) {
            out->largest_free_block = max_run_bytes;
        }
        out->free_payload_bytes = bucket_free_bytes + s->free_pages * MCK_PAGE_SIZE;
    }
}

const char *allocator_type_name(AllocatorType type) {
    return (type == ALLOC_BEST_FIT) ? "Best-Fit" : "McKusick-Karel";
}