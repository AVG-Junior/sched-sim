/* heap.c — fixed-capacity binary heap (see heap.h). */
#include "heap.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *slot(const Heap *h, size_t i)
{
    return h->data + i * h->elem;
}

int heap_init(Heap *h, size_t elem_size, size_t cap, HeapLess less)
{
    if (h == NULL) {
        return HEAP_ERR_ARG;
    }
    h->data = NULL;
    h->elem = 0;
    h->len = 0;
    h->cap = 0;
    h->less = NULL;
    if (elem_size == 0 || cap == 0 || less == NULL) {
        return HEAP_ERR_ARG;
    }
    /* (cap + 1) * elem_size must not overflow. */
    if (cap > SIZE_MAX / elem_size - 1) {
        return HEAP_ERR_ARG;
    }
    h->data = malloc((cap + 1) * elem_size);
    if (h->data == NULL) {
        return HEAP_ERR_NOMEM;
    }
    h->elem = elem_size;
    h->cap = cap;
    h->less = less;
    return HEAP_OK;
}

void heap_free(Heap *h)
{
    if (h == NULL) {
        return;
    }
    free(h->data);
    h->data = NULL;
    h->elem = 0;
    h->len = 0;
    h->cap = 0;
    h->less = NULL;
}

int heap_push(Heap *h, const void *elem)
{
    if (h == NULL || h->data == NULL || elem == NULL) {
        return HEAP_ERR_ARG;
    }
    if (h->len >= h->cap) {
        return HEAP_FULL;
    }
    unsigned char *scratch = slot(h, h->cap);
    memcpy(scratch, elem, h->elem);

    size_t i = h->len;
    while (i > 0) {
        size_t parent = (i - 1) / 2;
        if (!h->less(scratch, slot(h, parent))) {
            break;
        }
        memcpy(slot(h, i), slot(h, parent), h->elem);
        i = parent;
    }
    memcpy(slot(h, i), scratch, h->elem);
    h->len++;
    return HEAP_OK;
}

int heap_peek(const Heap *h, void *out)
{
    if (h == NULL || h->data == NULL || out == NULL) {
        return HEAP_ERR_ARG;
    }
    if (h->len == 0) {
        return HEAP_EMPTY;
    }
    memcpy(out, slot(h, 0), h->elem);
    return HEAP_OK;
}

int heap_pop(Heap *h, void *out)
{
    if (h == NULL || h->data == NULL || out == NULL) {
        return HEAP_ERR_ARG;
    }
    if (h->len == 0) {
        return HEAP_EMPTY;
    }
    memcpy(out, slot(h, 0), h->elem);
    h->len--;
    if (h->len == 0) {
        return HEAP_OK;
    }

    /* Sift the former last element down from the root. */
    unsigned char *scratch = slot(h, h->cap);
    memcpy(scratch, slot(h, h->len), h->elem);
    size_t i = 0;
    for (;;) {
        size_t child = 2 * i + 1;
        if (child >= h->len) {
            break;
        }
        if (child + 1 < h->len && h->less(slot(h, child + 1), slot(h, child))) {
            child++;
        }
        if (!h->less(slot(h, child), scratch)) {
            break;
        }
        memcpy(slot(h, i), slot(h, child), h->elem);
        i = child;
    }
    memcpy(slot(h, i), scratch, h->elem);
    return HEAP_OK;
}

size_t heap_len(const Heap *h)
{
    return h == NULL ? 0 : h->len;
}

void heap_clear(Heap *h)
{
    if (h != NULL) {
        h->len = 0;
    }
}
