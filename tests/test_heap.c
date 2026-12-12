/* test_heap.c — unit tests for src/heap.c (D1 acceptance). */
#include "heap.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            (void)fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* Total order: key, then id, then seq (mirrors the engine's tie-breaking). */
typedef struct {
    double key;
    int id;
    int seq;
} Item;

static int item_cmp(const Item *a, const Item *b)
{
    if (a->key < b->key) {
        return -1;
    }
    if (b->key < a->key) {
        return 1;
    }
    if (a->id != b->id) {
        return a->id < b->id ? -1 : 1;
    }
    if (a->seq != b->seq) {
        return a->seq < b->seq ? -1 : 1;
    }
    return 0;
}

static int item_less(const void *a, const void *b)
{
    return item_cmp(a, b) < 0;
}

static int item_qsort_cmp(const void *a, const void *b)
{
    return item_cmp(a, b);
}

/* Key-only order: ties are unordered (checks that popping stays sorted). */
static int key_less(const void *a, const void *b)
{
    return ((const Item *)a)->key < ((const Item *)b)->key;
}

static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;

static uint64_t rng_next(void)
{
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
    return rng_state * 0x2545F4914F6CDD1DULL;
}

/* `ties` > 0 draws keys from a tiny set so many items share a key. */
static Item random_item(int seq, unsigned ties)
{
    Item it;
    uint64_t r = rng_next();
    it.key = ties > 0 ? (double)(r % ties) : (double)(r >> 11) / 1024.0;
    it.id = (int)((r >> 7) % 64U);
    it.seq = seq;
    return it;
}

static void test_random_sorted(size_t n, unsigned ties)
{
    Heap h;
    Item *ref = malloc(n * sizeof *ref);
    CHECK(ref != NULL);
    CHECK(heap_init(&h, sizeof(Item), n, item_less) == HEAP_OK);
    if (ref == NULL || h.data == NULL) {
        free(ref);
        heap_free(&h);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        ref[i] = random_item((int)i, ties);
        CHECK(heap_push(&h, &ref[i]) == HEAP_OK);
    }
    CHECK(heap_len(&h) == n);
    qsort(ref, n, sizeof *ref, item_qsort_cmp);
    int mismatches = 0;
    for (size_t i = 0; i < n; i++) {
        Item out;
        CHECK(heap_pop(&h, &out) == HEAP_OK);
        if (item_cmp(&out, &ref[i]) != 0) {
            mismatches++;
        }
    }
    CHECK(mismatches == 0);
    CHECK(heap_len(&h) == 0);
    heap_free(&h);
    free(ref);
}

/* Interleaved push/pop against a sorted-array model. */
static void test_interleaved(size_t ops)
{
    Heap h;
    Item *model = malloc(ops * sizeof *model);
    size_t m = 0;
    CHECK(model != NULL);
    CHECK(heap_init(&h, sizeof(Item), ops, item_less) == HEAP_OK);
    if (model == NULL || h.data == NULL) {
        free(model);
        heap_free(&h);
        return;
    }
    int mismatches = 0;
    for (size_t i = 0; i < ops; i++) {
        if (m == 0 || rng_next() % 3U != 0U) {
            Item it = random_item((int)i, 16);
            CHECK(heap_push(&h, &it) == HEAP_OK);
            model[m++] = it;
        } else {
            size_t best = 0;
            for (size_t k = 1; k < m; k++) {
                if (item_cmp(&model[k], &model[best]) < 0) {
                    best = k;
                }
            }
            Item out;
            CHECK(heap_pop(&h, &out) == HEAP_OK);
            if (item_cmp(&out, &model[best]) != 0) {
                mismatches++;
            }
            model[best] = model[--m];
        }
    }
    CHECK(mismatches == 0);
    CHECK(heap_len(&h) == m);
    heap_free(&h);
    free(model);
}

static void test_key_only_ties(void)
{
    enum { N = 1000 };
    Heap h;
    CHECK(heap_init(&h, sizeof(Item), N, key_less) == HEAP_OK);
    for (int i = 0; i < N; i++) {
        Item it = random_item(i, 5);
        CHECK(heap_push(&h, &it) == HEAP_OK);
    }
    double prev = -1.0;
    for (int i = 0; i < N; i++) {
        Item out;
        CHECK(heap_pop(&h, &out) == HEAP_OK);
        CHECK(!(out.key < prev));
        prev = out.key;
    }
    heap_free(&h);
}

static void test_boundaries(void)
{
    Heap h;
    Item a = {1.0, 3, 0};
    Item b = {1.0, 2, 1};
    Item out;

    /* init argument validation */
    CHECK(heap_init(NULL, sizeof(Item), 4, item_less) == HEAP_ERR_ARG);
    CHECK(heap_init(&h, 0, 4, item_less) == HEAP_ERR_ARG);
    CHECK(heap_init(&h, sizeof(Item), 0, item_less) == HEAP_ERR_ARG);
    CHECK(heap_init(&h, sizeof(Item), 4, NULL) == HEAP_ERR_ARG);
    CHECK(heap_init(&h, sizeof(Item), SIZE_MAX / sizeof(Item), item_less) == HEAP_ERR_ARG);
    heap_free(&h); /* safe after a failed init */

    /* capacity 1: push, full, pop, empty */
    CHECK(heap_init(&h, sizeof(Item), 1, item_less) == HEAP_OK);
    CHECK(heap_pop(&h, &out) == HEAP_EMPTY);
    CHECK(heap_peek(&h, &out) == HEAP_EMPTY);
    CHECK(heap_push(&h, &a) == HEAP_OK);
    CHECK(heap_push(&h, &b) == HEAP_FULL);
    CHECK(heap_peek(&h, &out) == HEAP_OK && out.id == 3);
    CHECK(heap_len(&h) == 1);
    CHECK(heap_pop(&h, &out) == HEAP_OK && out.id == 3);
    CHECK(heap_len(&h) == 0);

    /* equal key: smaller id first, via the explicit tie-break */
    CHECK(heap_push(&h, &a) == HEAP_OK);
    heap_clear(&h);
    CHECK(heap_len(&h) == 0);
    heap_free(&h);
    CHECK(heap_init(&h, sizeof(Item), 2, item_less) == HEAP_OK);
    CHECK(heap_push(&h, &a) == HEAP_OK);
    CHECK(heap_push(&h, &b) == HEAP_OK);
    CHECK(heap_pop(&h, &out) == HEAP_OK && out.id == 2);
    CHECK(heap_pop(&h, &out) == HEAP_OK && out.id == 3);

    /* NULL arguments */
    CHECK(heap_push(NULL, &a) == HEAP_ERR_ARG);
    CHECK(heap_push(&h, NULL) == HEAP_ERR_ARG);
    CHECK(heap_pop(&h, NULL) == HEAP_ERR_ARG);
    CHECK(heap_pop(NULL, &out) == HEAP_ERR_ARG);
    CHECK(heap_len(NULL) == 0);
    heap_free(&h);
    heap_free(&h); /* double free is a no-op */
    heap_free(NULL);
}

int main(void)
{
    test_random_sorted(100000, 0); /* 1e5 distinct-ish keys */
    test_random_sorted(100000, 4); /* 1e5 items, 4 distinct keys */
    test_random_sorted(1, 0);
    test_interleaved(20000);
    test_key_only_ties();
    test_boundaries();
    if (failures != 0) {
        (void)fprintf(stderr, "test_heap: %d check(s) failed\n", failures);
        return 1;
    }
    (void)puts("test_heap: all checks passed");
    return 0;
}
