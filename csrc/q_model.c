#include "q_model.h"
#include <stdlib.h>
#include <string.h>

static bool valid_allocator(const q_allocator *a) {
    return !a || (a->allocate && a->release);
}
static void *allocate(const q_allocator *a, size_t n) {
    return a ? a->allocate(a->context, n) : malloc(n);
}
static void release(const q_allocator *a, void *p) {
    if (p) { if (a) a->release(a->context, p); else free(p); }
}
static q_status copy_text(char **out, const char *source, const q_allocator *a) {
    size_t n = 0;
    char *copy;
    if (!source) source = "";
    while (n <= Q_MAX_TEXT_BYTES && source[n]) ++n;
    if (n > Q_MAX_TEXT_BYTES) return Q_LIMIT;
    copy = allocate(a, n + 1);
    if (!copy) return Q_OUT_OF_MEMORY;
    memcpy(copy, source, n + 1);
    *out = copy;
    return Q_OK;
}
q_status q_text_set(char **owned, const char *source, const q_allocator *a) {
    char *copy = NULL;
    q_status status;
    if (!owned || !valid_allocator(a)) return Q_INVALID;
    status = copy_text(&copy, source, a);
    if (status != Q_OK) return status;
    release(a, *owned);
    *owned = copy;
    return Q_OK;
}
void q_song_init(q_song *song) { if (song) memset(song, 0, sizeof(*song)); }
void q_song_dispose(q_song *song, const q_allocator *a) {
    if (!song) return;
    release(a, song->id); release(a, song->title); release(a, song->artist);
    release(a, song->album); release(a, song->unavailable_reason);
    q_song_init(song);
}
q_status q_song_clone(q_song *destination, const q_song *source, const q_allocator *a) {
    q_song copy;
    q_status status;
    if (!destination || !source || !valid_allocator(a) || source->kind < Q_SONG || source->kind > Q_LIBRARY_PLAYLIST) return Q_INVALID;
    q_song_init(&copy);
    copy.kind = source->kind; copy.playable = source->playable; copy.duration_ms = source->duration_ms;
    status = copy_text(&copy.id, source->id, a);
    if (status == Q_OK) status = copy_text(&copy.title, source->title, a);
    if (status == Q_OK) status = copy_text(&copy.artist, source->artist, a);
    if (status == Q_OK) status = copy_text(&copy.album, source->album, a);
    if (status == Q_OK) status = copy_text(&copy.unavailable_reason, source->unavailable_reason, a);
    if (status != Q_OK) { q_song_dispose(&copy, a); return status; }
    q_song_dispose(destination, a);
    *destination = copy;
    return Q_OK;
}
bool q_song_can_play(const q_song *song) {
    return song && song->kind == Q_SONG && song->playable && song->id && song->id[0];
}
void q_page_init(q_page *page) {
    if (page) { memset(page, 0, sizeof(*page)); page->selected = Q_NONE; }
}
void q_page_dispose(q_page *page, const q_allocator *a) {
    size_t i;
    if (!page) return;
    for (i = 0; i < page->count; ++i) q_song_dispose(&page->items[i], a);
    release(a, page->items); release(a, page->next); release(a, page->term); release(a, page->title);
    q_page_init(page);
}
static q_status validate_page(const q_page *page) {
    if (!page || (page->count && !page->items)) return Q_INVALID;
    if (page->count > Q_MAX_ITEMS) return Q_LIMIT;
    if (page->selected != Q_NONE && page->selected >= page->count) return Q_INVALID;
    return Q_OK;
}
q_status q_page_clone(q_page *destination, const q_page *source, const q_allocator *a) {
    q_page copy;
    q_status status;
    size_t i;
    if (!destination || !valid_allocator(a)) return Q_INVALID;
    status = validate_page(source);
    if (status != Q_OK) return status;
    q_page_init(&copy);
    if (source->count) {
        copy.items = allocate(a, source->count * sizeof(*copy.items));
        if (!copy.items) return Q_OUT_OF_MEMORY;
        memset(copy.items, 0, source->count * sizeof(*copy.items));
    }
    for (i = 0; i < source->count; ++i) {
        status = q_song_clone(&copy.items[i], &source->items[i], a);
        if (status != Q_OK) break;
        ++copy.count;
    }
    if (status == Q_OK) status = copy_text(&copy.next, source->next, a);
    if (status == Q_OK) status = copy_text(&copy.term, source->term, a);
    if (status == Q_OK) status = copy_text(&copy.title, source->title, a);
    if (status != Q_OK) { q_page_dispose(&copy, a); return status; }
    copy.selected = source->selected; copy.loaded = source->loaded;
    q_page_dispose(destination, a);
    *destination = copy;
    return Q_OK;
}
static bool already_present(const q_song *items, size_t count, const q_song *song) {
    size_t i;
    if (!song->id || !song->id[0]) return false;
    for (i = 0; i < count; ++i)
        if (items[i].kind == song->kind && items[i].id && strcmp(items[i].id, song->id) == 0) return true;
    return false;
}
q_status q_page_append(q_page *destination, const q_page *next_page, const q_allocator *a) {
    q_song *items = NULL;
    char *next = NULL;
    size_t i, added = 0, count;
    q_status status;
    if (!valid_allocator(a)) return Q_INVALID;
    status = validate_page(destination);
    if (status == Q_OK) status = validate_page(next_page);
    if (status != Q_OK) return status;
    for (i = 0; i < next_page->count; ++i)
        if (!already_present(destination->items, destination->count, &next_page->items[i]) &&
            !already_present(next_page->items, i, &next_page->items[i])) ++added;
    if (added > Q_MAX_ITEMS - destination->count) return Q_LIMIT;
    count = destination->count;
    if (count + added) {
        items = allocate(a, (count + added) * sizeof(*items));
        if (!items) return Q_OUT_OF_MEMORY;
        memset(items, 0, (count + added) * sizeof(*items));
        if (count) memcpy(items, destination->items, count * sizeof(*items));
    }
    for (i = 0; i < next_page->count; ++i) {
        if (already_present(items, count, &next_page->items[i])) continue;
        status = q_song_clone(&items[count], &next_page->items[i], a);
        if (status != Q_OK) break;
        ++count;
    }
    if (status == Q_OK) status = copy_text(&next, next_page->next, a);
    if (status != Q_OK) {
        for (i = destination->count; i < count; ++i) q_song_dispose(&items[i], a);
        release(a, items);
        return status;
    }
    /* Old song fields were moved, not cloned. Release only the old array. */
    release(a, destination->items); release(a, destination->next);
    destination->items = items; destination->count = count; destination->next = next;
    destination->loaded = true;
    return Q_OK;
}
void q_queue_init(q_queue *queue) {
    if (queue) { memset(queue, 0, sizeof(*queue)); queue->current = Q_NONE; }
}
void q_queue_dispose(q_queue *queue, const q_allocator *a) {
    size_t i;
    if (!queue) return;
    for (i = 0; i < queue->count; ++i) q_song_dispose(&queue->items[i], a);
    release(a, queue->items);
    q_queue_init(queue);
}
q_status q_queue_append(q_queue *queue, const q_song *song, const q_allocator *a) {
    q_song copy, *items;
    size_t capacity;
    q_status status;
    if (!queue || !valid_allocator(a)) return Q_INVALID;
    if (!q_song_can_play(song)) return Q_UNPLAYABLE;
    if (queue->count >= Q_MAX_ITEMS) return Q_LIMIT;
    q_song_init(&copy);
    status = q_song_clone(&copy, song, a);
    if (status != Q_OK) return status;
    if (queue->count == queue->capacity) {
        capacity = queue->capacity ? queue->capacity * 2 : 8;
        if (capacity > Q_MAX_ITEMS) capacity = Q_MAX_ITEMS;
        items = allocate(a, capacity * sizeof(*items));
        if (!items) { q_song_dispose(&copy, a); return Q_OUT_OF_MEMORY; }
        if (queue->count) memcpy(items, queue->items, queue->count * sizeof(*items));
        release(a, queue->items);
        queue->items = items; queue->capacity = capacity;
    }
    queue->items[queue->count++] = copy;
    return Q_OK;
}
q_status q_queue_build(q_queue *candidate, const q_page *source, size_t selected,
    size_t *skipped, const q_allocator *a) {
    q_queue copy;
    size_t i, ignored = 0;
    q_status status;
    if (!candidate || !valid_allocator(a)) return Q_INVALID;
    status = validate_page(source);
    if (status != Q_OK) return status;
    if (selected != Q_NONE && selected >= source->count) return Q_INVALID;
    if (selected != Q_NONE && !q_song_can_play(&source->items[selected])) return Q_UNPLAYABLE;
    q_queue_init(&copy);
    for (i = 0; i < source->count; ++i) {
        if (!q_song_can_play(&source->items[i])) { ++ignored; continue; }
        if (i == selected || copy.current == Q_NONE) copy.current = copy.count;
        status = q_queue_append(&copy, &source->items[i], a);
        if (status != Q_OK) { q_queue_dispose(&copy, a); return status; }
    }
    if (!copy.count) { q_queue_dispose(&copy, a); return Q_UNPLAYABLE; }
    q_queue_dispose(candidate, a);
    *candidate = copy;
    if (skipped) *skipped = ignored;
    return Q_OK;
}
void q_queue_commit(q_queue *live, q_queue *candidate, const q_allocator *a) {
    if (!live || !candidate || live == candidate) return;
    q_queue_dispose(live, a);
    *live = *candidate;
    q_queue_init(candidate);
}
q_status q_queue_set_current(q_queue *queue, size_t index) {
    if (!queue || index >= queue->count) return Q_INVALID;
    queue->current = index;
    return Q_OK;
}
q_status q_queue_remove(q_queue *queue, size_t index, const q_allocator *a) {
    if (!queue || index >= queue->count || !valid_allocator(a)) return Q_INVALID;
    if (index == queue->current) return Q_CURRENT_ITEM;
    q_song_dispose(&queue->items[index], a);
    if (index + 1 < queue->count) memmove(&queue->items[index], &queue->items[index + 1], (queue->count - index - 1) * sizeof(*queue->items));
    --queue->count;
    q_song_init(&queue->items[queue->count]);
    if (queue->current != Q_NONE && index < queue->current) --queue->current;
    return Q_OK;
}
void q_queue_clear_upcoming(q_queue *queue, const q_allocator *a) {
    size_t keep, i;
    if (!queue) return;
    keep = queue->current != Q_NONE && queue->current < queue->count ? queue->current + 1 : 0;
    for (i = keep; i < queue->count; ++i) q_song_dispose(&queue->items[i], a);
    queue->count = keep;
    if (!keep) queue->current = Q_NONE;
}
size_t q_queue_next(const q_queue *queue) {
    return queue && queue->current != Q_NONE && queue->current < queue->count && queue->current + 1 < queue->count ? queue->current + 1 : Q_NONE;
}
size_t q_queue_previous(const q_queue *queue) {
    return queue && queue->current != Q_NONE && queue->current < queue->count && queue->current > 0 ? queue->current - 1 : Q_NONE;
}
void q_result_init(q_result *result) {
    if (result) { memset(result, 0, sizeof(*result)); q_page_init(&result->page); }
}
void q_result_dispose(q_result *result, const q_allocator *a) {
    if (!result) return;
    q_page_dispose(&result->page, a);
    release(a, result->playback.track_id); release(a, result->error_message);
    q_result_init(result);
}
