/*
 * heap.h — fixed-capacity binary heap over opaque fixed-size elements.
 *
 * Internal to the engine (not part of the public interface). Storage is
 * allocated once in heap_init(); heap_push()/heap_pop() never allocate, so
 * they are safe inside the engine main loop.
 *
 * Ordering: heap_pop() returns an element x for which less(y, x) is false for
 * every other element y. A max-heap is a min-heap with an inverted `less`.
 * For reproducible results the comparator must be a strict total order
 * (break ties explicitly, e.g. by task id and sequence number).
 *
 * Ownership: the heap owns its storage; call heap_free() exactly once.
 * Elements are copied in and out by value (memcpy of `elem` bytes).
 */
#ifndef SCHED_HEAP_H
#define SCHED_HEAP_H

#include <stddef.h>

#define HEAP_OK 0
#define HEAP_ERR_ARG (-1)   /* NULL / zero size / overflow */
#define HEAP_ERR_NOMEM (-2) /* allocation failed */
#define HEAP_FULL (-3)      /* push on a full heap */
#define HEAP_EMPTY (-4)     /* pop/peek on an empty heap */

/* Returns nonzero iff `a` must be popped before `b`. */
typedef int (*HeapLess)(const void *a, const void *b);

typedef struct {
    unsigned char *data; /* (cap + 1) slots; the extra slot is scratch space */
    size_t elem;         /* bytes per element */
    size_t len;
    size_t cap;
    HeapLess less;
} Heap;

/* Allocates room for `cap` elements of `elem_size` bytes. On any failure `*h`
 * is left empty and safe to pass to heap_free(). */
int heap_init(Heap *h, size_t elem_size, size_t cap, HeapLess less);

/* Releases storage; safe on a zeroed, failed or already freed heap. */
void heap_free(Heap *h);

/* Copies `*elem` in. O(log n). Returns HEAP_FULL when len == cap. */
int heap_push(Heap *h, const void *elem);

/* Copies the top element to `out` and removes it. O(log n). */
int heap_pop(Heap *h, void *out);

/* Copies the top element to `out` without removing it. O(1). */
int heap_peek(const Heap *h, void *out);

size_t heap_len(const Heap *h);

/* Removes all elements, keeps the storage. */
void heap_clear(Heap *h);

#endif /* SCHED_HEAP_H */
