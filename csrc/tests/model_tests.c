#include "../q_model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(condition) do { ++checks; if (!(condition)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); exit(1); } } while (0)

typedef union allocation_header {
    /* Alignment covers every model field without MSVC's missing C max_align_t. */
    long double floating_alignment;
    void *pointer_alignment;
    uint64_t integer_alignment;
    struct { uint64_t magic; size_t size; } value;
} allocation_header;
typedef struct memory {
    size_t calls, fail_at, live, bytes;
} memory;
static void *tracked_allocate(void *context, size_t size) {
    memory *m = context;
    allocation_header *header;
    ++m->calls;
    if (m->fail_at && m->calls == m->fail_at) return NULL;
    header = malloc(sizeof(*header) + size);
    CHECK(header != NULL);
    header->value.magic = UINT64_C(0x51756965744D7573);
    header->value.size = size;
    ++m->live; m->bytes += size;
    return header + 1;
}
static void tracked_release(void *context, void *pointer) {
    memory *m = context;
    allocation_header *header = (allocation_header *)pointer - 1;
    CHECK(header->value.magic == UINT64_C(0x51756965744D7573));
    CHECK(m->live > 0 && m->bytes >= header->value.size);
    --m->live; m->bytes -= header->value.size;
    header->value.magic = 0;
    memset(pointer, 0xDD, header->value.size);
    free(header);
}
static q_allocator allocator(memory *m) {
    q_allocator result = { tracked_allocate, tracked_release, m };
    return result;
}
static q_song track(char *id, char *title) {
    q_song result;
    q_song_init(&result);
    result.id = id; result.title = title;
    result.artist = "Artist"; result.album = "Album";
    result.duration_ms = 180000; result.playable = true;
    return result;
}
static q_page page(q_song *items, size_t count) {
    q_page result;
    q_page_init(&result);
    result.items = items; result.count = count;
    result.next = "opaque:next-page"; result.term = "original search";
    result.title = "Fixture collection"; result.loaded = true;
    return result;
}
static void check_empty(const memory *m) { CHECK(m->live == 0); CHECK(m->bytes == 0); }

static void clone_and_pagination(void) {
    memory m = {0}; q_allocator a = allocator(&m);
    q_song source[] = { track("official:one", "One"), track("official:two", "Two") };
    q_song incoming[] = { source[1], track("official:three", "Three"), track("", "Unavailable 1"), track("", "Unavailable 2") };
    q_page borrowed = page(source, 2), next = page(incoming, 4), owned;
    q_page_init(&owned);
    borrowed.selected = 1;
    incoming[2].playable = incoming[3].playable = false;
    next.term = "a different edit draft must not replace the query";
    next.next = "";
    CHECK(q_page_clone(&owned, &borrowed, &a) == Q_OK);
    CHECK(owned.items != borrowed.items && owned.items[0].id != borrowed.items[0].id);
    CHECK(q_page_append(&owned, &next, &a) == Q_OK);
    CHECK(owned.count == 5 && owned.selected == 1 && owned.loaded);
    CHECK(strcmp(owned.term, "original search") == 0 && owned.next[0] == 0);
    CHECK(strcmp(owned.items[2].id, "official:three") == 0);
    CHECK(strcmp(owned.items[3].title, "Unavailable 1") == 0);
    CHECK(strcmp(owned.items[4].title, "Unavailable 2") == 0);
    CHECK(q_page_clone(&owned, &owned, &a) == Q_OK); /* Self clone is safe. */
    CHECK(owned.count == 5 && owned.selected == 1);
    CHECK(q_text_set(&owned.title, owned.title, &a) == Q_OK);
    q_page_dispose(&owned, &a); q_page_dispose(&owned, &a);
    check_empty(&m);
}

static void transactional_queue(void) {
    memory m = {0}; q_allocator a = allocator(&m);
    q_song rows[] = { track("a", "A"), track("", "Unavailable"), track("b", "B"), track("b", "B repeated") };
    q_song old = track("old", "Old current song"), album = track("album:1", "A container");
    q_page borrowed = page(rows, 4), browse;
    q_queue live, candidate;
    size_t skipped = 99;
    rows[1].playable = false; rows[1].unavailable_reason = "Unavailable in this region";
    album.kind = Q_ALBUM;
    q_page_init(&browse); q_queue_init(&live); q_queue_init(&candidate);
    CHECK(q_page_clone(&browse, &borrowed, &a) == Q_OK);
    CHECK(q_queue_append(&live, &old, &a) == Q_OK);
    CHECK(live.current == Q_NONE);
    CHECK(q_queue_set_current(&live, 0) == Q_OK);
    CHECK(q_queue_build(&candidate, &browse, 2, &skipped, &a) == Q_OK);
    CHECK(candidate.count == 3 && candidate.current == 1 && skipped == 1);
    CHECK(strcmp(candidate.items[2].title, "B repeated") == 0); /* Duplicates retain playlist order. */
    CHECK(strcmp(live.items[live.current].id, "old") == 0); /* Before engine ACK. */
    q_queue_dispose(&candidate, &a); /* Engine cancelled/failed: no commit. */
    CHECK(strcmp(live.items[live.current].id, "old") == 0);
    CHECK(q_queue_build(&candidate, &browse, Q_NONE, &skipped, &a) == Q_OK);
    CHECK(candidate.current == 0);
    CHECK(q_queue_build(&candidate, &browse, 1, &skipped, &a) == Q_UNPLAYABLE);
    CHECK(candidate.count == 3 && candidate.current == 0); /* Failure leaves candidate intact. */
    q_queue_commit(&live, &candidate, &a);
    CHECK(candidate.items == NULL && candidate.current == Q_NONE && live.count == 3);
    q_page_dispose(&browse, &a); /* Browsing owns a different copy. */
    CHECK(strcmp(live.items[0].id, "a") == 0);
    CHECK(q_queue_set_current(&live, 1) == Q_OK);
    CHECK(q_queue_previous(&live) == 0 && q_queue_next(&live) == 2);
    CHECK(q_queue_remove(&live, 1, &a) == Q_CURRENT_ITEM);
    CHECK(q_queue_remove(&live, 0, &a) == Q_OK);
    CHECK(live.current == 0 && strcmp(live.items[0].id, "b") == 0);
    CHECK(q_queue_append(&live, &album, &a) == Q_UNPLAYABLE);
    CHECK(q_queue_append(&live, &live.items[0], &a) == Q_OK); /* Aliased input. */
    q_queue_clear_upcoming(&live, &a);
    CHECK(live.count == 1 && live.current == 0 && q_queue_next(&live) == Q_NONE);
    CHECK(q_queue_set_current(&live, 99) == Q_INVALID && live.current == 0);
    CHECK(q_queue_remove(&live, 99, &a) == Q_INVALID);
    q_queue_dispose(&live, &a);
    CHECK(q_queue_append(&live, &old, &a) == Q_OK);
    q_queue_clear_upcoming(&live, &a);
    CHECK(live.count == 0 && live.current == Q_NONE);
    q_queue_dispose(&live, &a); q_queue_dispose(&candidate, &a);
    check_empty(&m);
}

static void all_allocation_failures(void) {
    size_t fail;
    for (fail = 1; fail <= 48; ++fail) {
        memory m = {0}; q_allocator a = allocator(&m);
        q_song rows[] = { track("1", "One"), track("2", "Two"), track("3", "Three") };
        q_page source = page(rows, 3), initial = page(rows, 1), target;
        q_queue candidate;
        q_status status;
        size_t baseline;
        q_page_init(&target); q_queue_init(&candidate);
        CHECK(q_page_clone(&target, &initial, &a) == Q_OK);
        baseline = m.live; m.calls = 0; m.fail_at = fail;
        status = q_page_clone(&target, &source, &a);
        CHECK(status == Q_OK || status == Q_OUT_OF_MEMORY);
        if (status != Q_OK) {
            CHECK(target.count == 1 && strcmp(target.items[0].title, "One") == 0);
            CHECK(m.live == baseline);
        }
        m.fail_at = 0; q_page_dispose(&target, &a);
        CHECK(q_page_clone(&target, &initial, &a) == Q_OK);
        baseline = m.live; m.calls = 0; m.fail_at = fail;
        status = q_page_append(&target, &source, &a);
        CHECK(status == Q_OK || status == Q_OUT_OF_MEMORY);
        if (status != Q_OK) { CHECK(target.count == 1 && strcmp(target.next,"opaque:next-page") == 0); CHECK(m.live == baseline); }
        else CHECK(target.count == 3);
        m.fail_at = 0;
        CHECK(q_queue_build(&candidate, &initial, Q_NONE, NULL, &a) == Q_OK);
        baseline = m.live; m.calls = 0; m.fail_at = fail;
        status = q_queue_build(&candidate, &source, 2, NULL, &a);
        CHECK(status == Q_OK || status == Q_OUT_OF_MEMORY);
        if (status != Q_OK) { CHECK(candidate.count == 1 && candidate.current == 0); CHECK(m.live == baseline); }
        else CHECK(candidate.count == 3 && candidate.current == 2);
        m.fail_at = 0;
        q_page_dispose(&target, &a); q_queue_dispose(&candidate, &a);
        check_empty(&m);
    }
}

static void envelope_and_limits(void) {
    memory m = {0}; q_allocator a = allocator(&m);
    q_result result;
    q_song one = track("one", "One");
    q_page source = page(&one, 1), too_many = source;
    q_queue queue;
    char *large = malloc(Q_MAX_TEXT_BYTES + 2);
    CHECK(large != NULL);
    memset(large, 'x', Q_MAX_TEXT_BYTES + 1); large[Q_MAX_TEXT_BYTES + 1] = 0;
    q_result_init(&result); q_queue_init(&queue);
    result.request_id = 77; result.view_generation = 3; result.operation = Q_OP_SEARCH;
    CHECK(q_page_clone(&result.page, &source, &a) == Q_OK);
    CHECK(q_text_set(&result.error_message, "Safe error", &a) == Q_OK);
    CHECK(q_text_set(&result.playback.track_id, "official:one", &a) == Q_OK);
    CHECK(q_text_set(&result.error_message, large, &a) == Q_LIMIT);
    CHECK(strcmp(result.error_message, "Safe error") == 0);
    too_many.count = Q_MAX_ITEMS + 1;
    CHECK(q_page_clone(&result.page, &too_many, &a) == Q_LIMIT);
    CHECK(q_queue_build(&queue, &too_many, Q_NONE, NULL, &a) == Q_LIMIT);
    CHECK(result.page.count == 1 && queue.count == 0);
    q_result_dispose(&result, &a); q_result_dispose(&result, &a);
    CHECK(result.request_id == 0 && result.page.selected == Q_NONE);
    check_empty(&m); free(large);
    /* Default allocation path uses only the ISO C allocator. */
    CHECK(q_queue_append(&queue, &one, NULL) == Q_OK);
    q_queue_dispose(&queue, NULL);
}

static void queue_stress(void) {
    memory m = {0}; q_allocator a = allocator(&m);
    q_queue queue;
    q_song one = track("opaque:unicode", "\xE9\x9F\xB3\xE4\xB9\x90");
    size_t i;
    q_queue_init(&queue);
    for (i = 0; i < 512; ++i) {
        CHECK(q_queue_append(&queue, &one, &a) == Q_OK);
        CHECK(q_queue_set_current(&queue, queue.count - 1) == Q_OK);
        if (queue.count > 4) CHECK(q_queue_remove(&queue, 0, &a) == Q_OK);
        CHECK(queue.current == queue.count - 1);
        CHECK(strcmp(queue.items[queue.current].title, one.title) == 0);
    }
    q_queue_dispose(&queue, &a);
    check_empty(&m);
}

int main(void) {
    clone_and_pagination();
    transactional_queue();
    all_allocation_failures();
    envelope_and_limits();
    queue_stress();
    printf("C11 model: %u checks passed; ownership/OOM/pagination/queue cleanup verified.\n", checks);
    return 0;
}
