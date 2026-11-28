#ifndef QUIET_MUSIC_MODEL_H
#define QUIET_MUSIC_MODEL_H

/* Engine-neutral C11 model. No network, account access, Windows handles or JSON.
 * Text and IDs are UTF-8. IDs/cursors are opaque: only the chosen official
 * engine may interpret them. All *_init functions are mandatory before use.
 *
 * Owned outputs use the allocator passed to the creating operation (NULL means
 * malloc/free). Use the SAME allocator for their entire lifetime. A source may
 * be a borrowed read-only descriptor; never dispose borrowed source objects.
 * Clone/append/build operations leave the destination unchanged on failure.
 * Models belong to the UI thread; a worker owns its separate request/result.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define Q_NONE ((size_t)-1)
#define Q_MAX_ITEMS ((size_t)5000)
#define Q_MAX_TEXT_BYTES ((size_t)65536)

typedef enum q_status {
    Q_OK = 0, Q_OUT_OF_MEMORY, Q_INVALID, Q_LIMIT,
    Q_UNPLAYABLE, Q_CURRENT_ITEM, Q_CANCELLED, Q_ENGINE_ERROR
} q_status;

typedef struct q_allocator {
    void *(*allocate)(void *context, size_t bytes);
    void (*release)(void *context, void *pointer);
    void *context;
} q_allocator;

typedef enum q_item_kind {
    Q_SONG = 0, Q_ALBUM, Q_PLAYLIST, Q_LIBRARY_PLAYLIST
} q_item_kind;

typedef struct q_song {
    q_item_kind kind;
    char *id;
    char *title;
    char *artist;
    char *album;
    char *unavailable_reason;
    uint64_t duration_ms;
    bool playable;
} q_song;

typedef struct q_page {
    q_song *items;
    size_t count;
    char *next; /* Opaque continuation supplied by the engine, never fabricated. */
    char *term; /* Query that produced this page, independent of the edit draft. */
    char *title;
    size_t selected;
    bool loaded;
} q_page;

typedef struct q_queue {
    q_song *items;
    size_t count;
    size_t capacity;
    size_t current; /* Q_NONE until a playback request succeeds. */
} q_queue;

typedef enum q_playback_status {
    Q_IDLE = 0, Q_BUFFERING, Q_PLAYING, Q_PAUSED, Q_ENDED, Q_PLAYBACK_ERROR
} q_playback_status;

typedef struct q_playback_state {
    q_playback_status status;
    char *track_id;
    uint64_t position_ms;
    uint64_t duration_ms;
    unsigned volume_percent;
} q_playback_state;

typedef enum q_operation {
    Q_OP_INITIALIZE = 0, Q_OP_SEARCH, Q_OP_LIBRARY, Q_OP_COLLECTION,
    Q_OP_PLAY, Q_OP_PAUSE, Q_OP_RESUME, Q_OP_SEEK, Q_OP_VOLUME, Q_OP_STATE,
    Q_OP_CONNECT_ACCOUNT
} q_operation;

/* Worker-to-UI envelope, allocated/owned by the producer until successful
 * PostMessage. After a successful post, only the UI may dispose/free it.
 * If posting fails, the worker disposes it. An obsolete generation is disposed
 * without changing the visible browse model; playback has its own request ID.
 * No credentials, cookies, tokens or raw provider responses belong here.
 * q_result_dispose releases fields, NOT the envelope object itself.
 */
typedef struct q_result {
    uint64_t request_id;
    uint64_t view_generation;
    q_operation operation;
    q_status status;
    q_page page;
    q_playback_state playback;
    char *error_message; /* Safe user-facing message, not a raw service error. */
} q_result;

q_status q_text_set(char **owned, const char *source, const q_allocator *allocator);
void q_song_init(q_song *song);
void q_song_dispose(q_song *song, const q_allocator *allocator);
q_status q_song_clone(q_song *destination, const q_song *source, const q_allocator *allocator);
bool q_song_can_play(const q_song *song);

void q_page_init(q_page *page);
void q_page_dispose(q_page *page, const q_allocator *allocator);
q_status q_page_clone(q_page *destination, const q_page *source, const q_allocator *allocator);
/* Append unique nonempty (kind,id) pairs; distinct unavailable rows with empty
 * IDs remain visible. Preserve query/title/selection; replace the next cursor.
 * A fully materialized collection should use clone, preserving duplicate songs.
 */
q_status q_page_append(q_page *destination, const q_page *next_page, const q_allocator *allocator);

void q_queue_init(q_queue *queue);
void q_queue_dispose(q_queue *queue, const q_allocator *allocator);
/* Build a candidate independently of the live queue. selected==Q_NONE starts
 * at the first playable song. A selected unavailable row returns Q_UNPLAYABLE.
 * A successful candidate includes ALL playable songs, retaining order and
 * duplicates, and current identifies the requested starting song.
 * Do not commit until the official engine confirms playback has started.
 */
q_status q_queue_build(q_queue *candidate, const q_page *source, size_t selected,
    size_t *skipped, const q_allocator *allocator);
void q_queue_commit(q_queue *live, q_queue *candidate, const q_allocator *allocator);
q_status q_queue_append(q_queue *queue, const q_song *song, const q_allocator *allocator);
/* For jumps within the live queue, commit current only after engine success. */
q_status q_queue_set_current(q_queue *queue, size_t index);
q_status q_queue_remove(q_queue *queue, size_t index, const q_allocator *allocator);
void q_queue_clear_upcoming(q_queue *queue, const q_allocator *allocator);
size_t q_queue_next(const q_queue *queue);
size_t q_queue_previous(const q_queue *queue);

void q_result_init(q_result *result);
void q_result_dispose(q_result *result, const q_allocator *allocator);

#endif
