#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "common.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

/* Системная память */

static void *os_alloc_pages(size_t size) {
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
}

static void os_free_pages(void *ptr, size_t size) {
    if (ptr && size > 0) {
        munmap(ptr, size);
    }
}

/* ГСЧ и время */

static uint32_t rng_state;

static uint32_t rng_next(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
}

/* Функциональные тесты */

static void test_allocator(AllocatorType type) {
    const size_t pool_size = 1024 * 1024;
    void *mem = os_alloc_pages(pool_size);
    assert(mem != NULL);

    Allocator *a = createMemoryAllocator(mem, pool_size, type);
    assert(a != NULL);

    /* 1. Нулевой запрос */
    assert(alloc(a, 0) == NULL);

    /* 2. Повторное использование блока (ловит баг с is_free == 1) */
    void *p1 = alloc(a, 32);
    assert(p1 != NULL);
    assert(((uintptr_t)p1 % ALIGNMENT) == 0);
    allocator_free(a, p1);

    void *p2 = alloc(a, 32);
    assert(p2 == p1);
    allocator_free(a, p2);

    AllocatorStats st;
    get_allocator_stats(a, &st);
    assert(st.alloc_ops == 2);
    assert(st.free_ops == 2);
    assert(st.payload_bytes == 0);

    /* 3. Проверка перекрытия и сохранности данных */
    enum { N = 64 };
    void *ptrs[N];
    size_t sizes[N];
    size_t test_sizes[] = {16, 17, 64, 255, 1024, 2048, 2049, 4096, 5000};
    size_t n_sizes = sizeof(test_sizes) / sizeof(test_sizes[0]);

    for (int i = 0; i < N; i++) {
        sizes[i] = test_sizes[i % n_sizes];
        ptrs[i] = alloc(a, sizes[i]);
        assert(ptrs[i] != NULL);
        assert(((uintptr_t)ptrs[i] % ALIGNMENT) == 0);
        memset(ptrs[i], (unsigned char)(0xA0 + (i & 0x1F)), sizes[i]);
    }
    for (int i = 0; i < N; i++) {
        unsigned char expected = (unsigned char)(0xA0 + (i & 0x1F));
        unsigned char *buf = (unsigned char *)ptrs[i];
        for (size_t k = 0; k < sizes[i]; k++) {
            assert(buf[k] == expected);
        }
        allocator_free(a, ptrs[i]);
    }

    /* 4. Защита от освобождения NULL и выхода за границы */
    allocator_free(a, NULL);
    get_allocator_stats(a, &st);
    assert(st.payload_bytes == 0);
    assert(st.alloc_ops == st.free_ops);

    /* 5. Исчерпание пула и восстановление */
    void *huge = alloc(a, pool_size * 2);
    assert(huge == NULL);
    get_allocator_stats(a, &st);
    assert(st.failed_alloc_ops == 1);

    void *after_oom = alloc(a, 128);
    assert(after_oom != NULL);
    allocator_free(a, after_oom);

    os_free_pages(mem, pool_size);
}

/* Бенчмарки */

typedef struct {
    const char *name;
    size_t pool_size;
    size_t count;        /* Число операций в фазах alloc/free */
    size_t mix_ops;      /* Число операций в смешанной фазе */
    size_t min_size;
    size_t max_size;
    unsigned int seed;
} Scenario;

typedef struct {
    int is_alloc;
    size_t size;
    size_t slot;         /* Индекс в массиве живых указателей */
} TraceOp;

typedef struct {
    double alloc_ms;
    double free_ms;
    double mix_ms;
    double req_util_pct; /* Запрошено пользователем / весь пул (на пике) */
    double int_frag_pct; /* (Выделено слотов - запрошено) / выделено слотов */
    double ext_frag_pct; /* Внешняя фрагментация после частичного освобождения */
    double meta_pct;     /* Накладные расходы метаданных / весь пул */
    size_t fail_ops;
} BenchResult;

static void shuffle_size_t(size_t *arr, size_t n) {
    for (size_t i = n; i > 1; i--) {
        size_t j = rng_next() % i;
        size_t tmp = arr[i - 1];
        arr[i - 1] = arr[j];
        arr[j] = tmp;
    }
}

static BenchResult run_scenario(const Scenario *sc, AllocatorType type) {
    BenchResult r;
    memset(&r, 0, sizeof(r));

    /* Заранее генерируем входные данные, чтобы ГСЧ не искажал замеры времени */
    size_t *sizes = (size_t *)malloc(sc->count * sizeof(size_t));
    size_t *free_order = (size_t *)malloc(sc->count * sizeof(size_t));
    void **ptrs = (void **)calloc(sc->count, sizeof(void *));
    TraceOp *trace = (TraceOp *)malloc(sc->mix_ops * sizeof(TraceOp));
    void **live = (void **)calloc(sc->mix_ops, sizeof(void *));
    size_t *live_req = (size_t *)calloc(sc->mix_ops, sizeof(size_t));

    rng_state = sc->seed;
    for (size_t i = 0; i < sc->count; i++) {
        sizes[i] = sc->min_size + (rng_next() % (sc->max_size - sc->min_size + 1));
        free_order[i] = i;
    }
    shuffle_size_t(free_order, sc->count);

    /* Смешанный сценарий: заранее моделируем последовательность alloc/free */
    size_t sim_live = 0;
    for (size_t i = 0; i < sc->mix_ops; i++) {
        double p = (double)(rng_next() & 0xFFFF) / 65536.0;
        if (p < 0.55 || sim_live == 0) {
            trace[i].is_alloc = 1;
            trace[i].size = sc->min_size + (rng_next() % (sc->max_size - sc->min_size + 1));
            trace[i].slot = sim_live++;
        } else {
            trace[i].is_alloc = 0;
            trace[i].size = 0;
            trace[i].slot = rng_next() % sim_live;
            sim_live--;
        }
    }

    void *mem = os_alloc_pages(sc->pool_size);
    Allocator *a = createMemoryAllocator(mem, sc->pool_size, type);
    assert(a != NULL);

    volatile uintptr_t checksum = 0;
    size_t req_sum = 0;

    /* Фаза 1: чистое выделение */
    double t0 = now_ms();
    for (size_t i = 0; i < sc->count; i++) {
        void *p = alloc(a, sizes[i]);
        ptrs[i] = p;
        if (p) {
            req_sum += sizes[i];
            checksum += (uintptr_t)p;
        }
    }
    double t1 = now_ms();
    r.alloc_ms = t1 - t0;

    /* Снимаем фактор использования и внутреннюю фрагментацию */
    AllocatorStats peak_st;
    get_allocator_stats(a, &peak_st);
    r.req_util_pct = 100.0 * (double)req_sum / (double)peak_st.total_memory;
    r.meta_pct = 100.0 * (double)peak_st.metadata_bytes / (double)peak_st.total_memory;
    if (peak_st.payload_bytes > 0) {
        double waste = (double)peak_st.payload_bytes - (double)req_sum;
        r.int_frag_pct = 100.0 * (waste > 0.0 ? waste : 0.0) / (double)peak_st.payload_bytes;
    }

    /* Фаза 2а: освобождаем половину в случайном порядке -> меряем внешнюю фрагментацию */
    size_t half = sc->count / 2;
    double tf0 = now_ms();
    for (size_t i = 0; i < half; i++) {
        size_t idx = free_order[i];
        if (ptrs[idx]) {
            allocator_free(a, ptrs[idx]);
            ptrs[idx] = NULL;
        }
    }
    double tf1 = now_ms();

    AllocatorStats mid_st;
    get_allocator_stats(a, &mid_st);
    if (mid_st.free_payload_bytes > 0) {
        r.ext_frag_pct = 100.0 * (double)(mid_st.free_payload_bytes - mid_st.largest_free_block)
                         / (double)mid_st.free_payload_bytes;
    }

    /* Фаза 2б: освобождаем оставшуюся половину */
    double tf2 = now_ms();
    for (size_t i = half; i < sc->count; i++) {
        size_t idx = free_order[i];
        if (ptrs[idx]) {
            allocator_free(a, ptrs[idx]);
            ptrs[idx] = NULL;
        }
    }
    double tf3 = now_ms();
    r.free_ms = (tf1 - tf0) + (tf3 - tf2);

    /* Фаза 3: смешанный прогон по заранее построенной трассе */
    size_t live_count = 0;
    double tm0 = now_ms();
    for (size_t i = 0; i < sc->mix_ops; i++) {
        if (trace[i].is_alloc) {
            void *p = alloc(a, trace[i].size);
            live[live_count] = p;
            live_req[live_count] = p ? trace[i].size : 0;
            live_count++;
            checksum += (uintptr_t)p;
        } else if (live_count > 0) {
            size_t idx = trace[i].slot % live_count;
            if (live[idx]) allocator_free(a, live[idx]);
            live[idx] = live[live_count - 1];
            live_req[idx] = live_req[live_count - 1];
            live_count--;
        }
    }
    for (size_t i = 0; i < live_count; i++) {
        if (live[i]) allocator_free(a, live[i]);
    }
    double tm1 = now_ms();
    r.mix_ms = tm1 - tm0;

    /* Финальная проверка: утечек быть не должно */
    AllocatorStats end_st;
    get_allocator_stats(a, &end_st);
    assert(end_st.payload_bytes == 0);
    assert(end_st.alloc_ops == end_st.free_ops);
    r.fail_ops = end_st.failed_alloc_ops;

    if (checksum == 0xDEADBEEFu) printf("unreachable\n");

    os_free_pages(mem, sc->pool_size);
    free(sizes);
    free(free_order);
    free(ptrs);
    free(trace);
    free(live);
    free(live_req);
    return r;
}

int main(void) {
    /* Сначала убеждаемся в корректности обоих аллокаторов */
    test_allocator(ALLOC_BEST_FIT);
    test_allocator(ALLOC_MCKUSICK);
    printf("Self-tests: PASSED (Best-Fit, McKusick-Karel)\n\n");

    const size_t POOL = 8u * 1024u * 1024u; /* 8 МБ, выделяется через mmap */
    const int REPEATS = 5;

    Scenario scenarios[] = {
        {"small_blocks",  POOL, 8000,  20000,   16,  512, 12345u},
        {"mixed_medium",  POOL, 2500,  10000,   32, 4096, 54321u},
        {"large_objects", POOL,  500,   2000, 2048, 8192, 99999u}
    };
    int nsc = (int)(sizeof(scenarios) / sizeof(scenarios[0]));

    printf("%-14s %-15s %8s %8s %8s %8s %8s %8s %6s %5s\n",
           "Scenario", "Allocator", "AllocMs", "FreeMs", "MixMs",
           "ReqUtil%", "IntFrag%", "ExtFrag%", "Meta%", "Fail");

    for (int s = 0; s < nsc; s++) {
        for (int t = 0; t < 2; t++) {
            BenchResult acc;
            memset(&acc, 0, sizeof(acc));

            for (int r = 0; r < REPEATS; r++) {
                Scenario cur = scenarios[s];
                cur.seed += (unsigned int)r * 777u;
                BenchResult br = run_scenario(&cur, (AllocatorType)t);
                acc.alloc_ms += br.alloc_ms;
                acc.free_ms += br.free_ms;
                acc.mix_ms += br.mix_ms;
                acc.req_util_pct += br.req_util_pct;
                acc.int_frag_pct += br.int_frag_pct;
                acc.ext_frag_pct += br.ext_frag_pct;
                acc.meta_pct += br.meta_pct;
                acc.fail_ops += br.fail_ops;
            }

            double d = (double)REPEATS;
            printf("%-14s %-15s %8.3f %8.3f %8.3f %7.1f%% %7.1f%% %7.1f%% %5.2f%% %5zu\n",
                   scenarios[s].name,
                   allocator_type_name((AllocatorType)t),
                   acc.alloc_ms / d, acc.free_ms / d, acc.mix_ms / d,
                   acc.req_util_pct / d, acc.int_frag_pct / d,
                   acc.ext_frag_pct / d, acc.meta_pct / d,
                   acc.fail_ops / (size_t)REPEATS);
        }
    }
    return 0;
}