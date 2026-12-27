/* Work split over the CPU's cores: a pool of threads kept for the app's life, started on first use. */

#pragma once

#include <cstddef>
#include <functional>

namespace oanim {

/* Calls `fn(begin, end)` over [0, count) in pieces of at least `grain`, on the pool's threads and this one,
 * returning once all are done. Runs on this thread alone when there is too little to share, when called from
 * the pool's own threads (nested), or while another thread's work has the pool. `fn` must be safe to run on
 * several threads at once over different pieces. */
void parallel_for(size_t count, size_t grain, const std::function<void(size_t begin, size_t end)> &fn);

/* parallel_for handing its work out one at a time (not in about four runs a thread), for a few heavy pieces that aren't
 * alike: the bands of rows through a line's middle, all in one run, kept the rest waiting. */
void parallel_for_each(size_t count, const std::function<void(size_t i)> &fn);

/* parallel_for that, called from inside the pool's work (nested), still shares: its pieces go on a list the pool's
 * threads take from once they have nothing else, the newest work first. Opt in only where `fn` reads no thread_local
 * state the caller set (the pool's threads have their own): many callers set such state around nested work
 * (deform.cc's readers, animation.cc's frames), which is why parallel_for runs nested work inline. The caller, while
 * it waits, takes pieces of its own work only, so nothing else runs inside its stack. */
void parallel_for_shared(size_t count, size_t grain, const std::function<void(size_t begin, size_t end)> &fn);

/* How many threads parallel_for shares work over (this one included). */
int parallel_threads();

/* `task` run later on a few threads of their own, below normal priority, one task a thread at a time (work the
 * caller doesn't wait for: a zoom's new stamps made while the last picture stands in). Their parallel_for runs on them
 * alone, so the pool stays the main thread's. `task` must hold copies of what it reads, or things that outlive it. */
void parallel_background(std::function<void()> task);
/* Returns once every task given to parallel_background so far has finished (before what they read is replaced: the
 * brush library). */
void parallel_background_wait();
/* Tasks given and not yet finished. */
int parallel_background_left();

}  // namespace oanim
