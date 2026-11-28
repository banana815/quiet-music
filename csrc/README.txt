QuietMusic C11 model foundation
==============================

This is an engine-neutral foundation, not a working music player.
Playback, Apple account authorization, catalogue access, native controls and
the tray are NOT connected here. It cannot replace the QuietMusic 0.3 app.
There is no fake player executable and no fallback to the previous amcore.

All maintained code in this directory is C11. The model only uses the C standard
library. It does not access accounts, read tokens, contact a server, start a
process, download files, or use a third-party runtime mirror. A future official
playback engine must provide authorized items and confirm playback independently.

Files
-----
q_model.h / q_model.c: owned UTF-8 songs, collection/search pages, pagination,
independent playback queues and worker result envelopes.
tests/model_tests.c: isolated ownership, allocation-failure, queue and pagination
tests. The test executable does not play audio or operate the desktop.

Windows build (Visual Studio C++ Desktop tools / CMake, but C compiler only)
-------------------------------------------------------------------------
From the repository root, in a Developer PowerShell or a terminal with CMake:

  cmake -S csrc -B artifacts/c-model-build -G "Visual Studio 18 2026" -A x64
  cmake --build artifacts/c-model-build --config Release
  ctest --test-dir artifacts/c-model-build -C Release --output-on-failure

Use "Visual Studio 17 2022" instead when that is your installed toolchain.
CMake declares LANGUAGES C only, requires C11, and builds a static model library
plus its test executable. MSVC builds enable /W4 /WX /utf-8 /sdl /guard:cf.
Use -DBUILD_TESTING=OFF for only the library.

Optional AddressSanitizer (requires the installed compiler's ASan component):

  cmake -S csrc -B artifacts/c-model-asan -G "Visual Studio 18 2026" -A x64 -DQM_ENABLE_ASAN=ON
  cmake --build artifacts/c-model-asan --config Release
  ctest --test-dir artifacts/c-model-asan -C Release --output-on-failure

Ownership / integration contract
--------------------------------
Initialize each owned object before use, and dispose it with the same allocator
that created it. NULL selects malloc/free. Borrowed source descriptors must not
be disposed. Clone/append/build operations preserve prior data on failure.

IDs and continuation cursors are opaque. q_page.term describes the submitted
query; UI edit drafts stay separate. Collection clones preserve repeated songs;
search-page append deduplicates nonempty (kind,id) pairs. Unavailable songs remain
visible and carry a reason. Pages/queues are bounded at 5000 items.

Browsing does not mutate q_queue. Build a candidate queue, request playback from
the future official engine, and commit it only after success. On failure or
cancellation, dispose the candidate and retain the old queue. Removing the
current song is refused; clearing pending songs retains current/previous items.

The UI owns its models; workers own separate request/result copies. A successful
PostMessage transfers result ownership to the UI; a failed post leaves disposal
to the worker. Ignore/dispose outdated view generations. Keep playback request
identity separate from browse generation. Results contain no tokens or raw
provider responses. Cancellation and engine shutdown are future adapter work,
not an implemented or tested playback capability of this foundation.
