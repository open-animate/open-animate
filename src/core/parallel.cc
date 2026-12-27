#include "core/parallel.hh"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <deque>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#elif defined(__linux__)
#  include <sys/resource.h>
#  include <sys/syscall.h>
#  include <unistd.h>
#elif defined(__APPLE__)
#  include <pthread.h>
#  include <pthread/qos.h>
#endif

namespace oanim {

namespace {

/* Whether this thread is one of the pool's (or a caller sharing out work): work it shares runs on it alone. */
thread_local bool t_in_pool = false;

/* One caller's work: its pieces are taken by counting up `next`; `left` counts pieces not yet finished. Each job
 * has its own counters, so a thread still finishing an earlier job never takes a piece of this one. */
struct Job {
  const std::function<void(size_t, size_t)> *fn = nullptr;
  size_t count = 0, piece = 1;
  std::atomic<size_t> next{0};
  std::atomic<size_t> left{0};
};

struct Pool {
  std::vector<std::thread> threads;
  std::mutex mutex;
  std::condition_variable wake, done;
  std::shared_ptr<Job> job;
  /* Nested work shared out (parallel_for_shared), newest last. */
  std::vector<std::shared_ptr<Job>> nested;
  uint64_t round = 0;
  /* One caller's work at a time; another caller meanwhile works alone. */
  std::mutex busy;

  Pool()
  {
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    const unsigned extra = std::min(cores, 16u) - 1;
    for (unsigned i = 0; i < extra; i++) {
      threads.emplace_back([this] { run(); });
      threads.back().detach();
    }
  }

  /* Takes the job's pieces until none are left. */
  void take(Job &j)
  {
    for (;;) {
      const size_t begin = j.next.fetch_add(j.piece);
      if (begin >= j.count) {
        return;
      }
      (*j.fn)(begin, std::min(begin + j.piece, j.count));
      if (j.left.fetch_sub(1) == 1) {
        std::lock_guard lock(mutex);
        done.notify_all();
      }
    }
  }

  /* Work with pieces still to take: the newest nested work first, then the caller's (call with `mutex` held). */
  std::shared_ptr<Job> open_job() const
  {
    for (auto it = nested.rbegin(); it != nested.rend(); ++it) {
      if ((*it)->next.load() < (*it)->count) {
        return *it;
      }
    }
    return job && job->next.load() < job->count ? job : nullptr;
  }

  void run()
  {
    t_in_pool = true;
    uint64_t seen = 0;
    for (;;) {
      std::shared_ptr<Job> j;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, [&] { return round != seen; });
        seen = round;
        j = open_job();
      }
      /* Nested work shared while this thread worked wakes it (a new round) only if it was waiting: so look again
       * before waiting. */
      while (j) {
        take(*j);
        std::lock_guard lock(mutex);
        seen = round;
        j = open_job();
      }
    }
  }
};

Pool &pool()
{
  /* Never destroyed: its threads are detached and live as long as the app. */
  static Pool *p = new Pool();
  return *p;
}

}  // namespace

namespace {

/* parallel_background's threads: a quarter of the cores (at least one), started on first use. */
struct Background {
  std::mutex mutex;
  std::condition_variable wake, done;
  std::deque<std::function<void()>> tasks;
  int left = 0;

  Background()
  {
#ifdef __EMSCRIPTEN__
    /* The iPad's engine has no threads: parallel_background runs its work at once. */
    return;
#endif
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    const unsigned count = std::clamp(cores / 4, 1u, 4u);
    for (unsigned i = 0; i < count; i++) {
      std::thread([this] { run(); }).detach();
    }
  }

  void run()
  {
    /* Work it shares runs on it alone (parallel_for), leaving the pool to the main thread. */
    t_in_pool = true;
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
    /* A thread has a niceness of its own here. */
    setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), 5);
#elif defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
    for (;;) {
      std::function<void()> task;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, [&] { return !tasks.empty(); });
        task = std::move(tasks.front());
        tasks.pop_front();
      }
      task();
      task = nullptr;
      std::lock_guard lock(mutex);
      if (--left == 0) {
        done.notify_all();
      }
    }
  }
};

Background &background()
{
  /* Never destroyed, as the pool. */
  static Background *b = new Background();
  return *b;
}

}  // namespace

void parallel_background(std::function<void()> task)
{
#ifdef __EMSCRIPTEN__
  task();
  return;
#endif
  Background &b = background();
  {
    std::lock_guard lock(b.mutex);
    b.tasks.push_back(std::move(task));
    b.left++;
  }
  b.wake.notify_one();
}

void parallel_background_wait()
{
  Background &b = background();
  std::unique_lock lock(b.mutex);
  b.done.wait(lock, [&] { return b.left == 0; });
}

int parallel_background_left()
{
  Background &b = background();
  std::lock_guard lock(b.mutex);
  return b.left;
}

int parallel_threads()
{
  return int(pool().threads.size()) + 1;
}

static void parallel_run(size_t count, size_t grain, bool one_by_one,
                         const std::function<void(size_t begin, size_t end)> &fn)
{
  grain = std::max<size_t>(grain, 1);
  if (count == 0) {
    return;
  }
  if (count <= grain || t_in_pool) {
    fn(0, count);
    return;
  }
  Pool &p = pool();
  std::unique_lock busy(p.busy, std::try_to_lock);
  if (!busy.owns_lock() || p.threads.empty()) {
    fn(0, count);
    return;
  }
  /* About four pieces a thread, so a slow piece doesn't hold the rest up. */
  const size_t threads = p.threads.size() + 1;
  auto j = std::make_shared<Job>();
  j->fn = &fn;
  j->count = count;
  j->piece = one_by_one ? grain : std::max(grain, (count + threads * 4 - 1) / (threads * 4));
  j->left = (count + j->piece - 1) / j->piece;
  {
    std::lock_guard lock(p.mutex);
    p.job = j;
    p.round++;
  }
  p.wake.notify_all();
  /* This thread works too, then waits for the pieces still running elsewhere. */
  t_in_pool = true;
  p.take(*j);
  t_in_pool = false;
  {
    std::unique_lock lock(p.mutex);
    p.done.wait(lock, [&] { return j->left.load() == 0; });
    /* Threads that wake late find no job, or this one with nothing left. */
    p.job.reset();
  }
}

void parallel_for(size_t count, size_t grain, const std::function<void(size_t begin, size_t end)> &fn)
{
  parallel_run(count, grain, false, fn);
}

void parallel_for_each(size_t count, const std::function<void(size_t i)> &fn)
{
  parallel_run(count, 1, true, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      fn(i);
    }
  });
}

void parallel_for_shared(size_t count, size_t grain, const std::function<void(size_t begin, size_t end)> &fn)
{
  grain = std::max<size_t>(grain, 1);
  if (count == 0) {
    return;
  }
  if (!t_in_pool || count <= grain) {
    parallel_for(count, grain, fn);
    return;
  }
  Pool &p = pool();
  if (p.threads.empty()) {
    fn(0, count);
    return;
  }
  const size_t threads = p.threads.size() + 1;
  auto j = std::make_shared<Job>();
  j->fn = &fn;
  j->count = count;
  j->piece = std::max(grain, (count + threads * 4 - 1) / (threads * 4));
  j->left = (count + j->piece - 1) / j->piece;
  {
    std::lock_guard lock(p.mutex);
    p.nested.push_back(j);
    p.round++;
  }
  p.wake.notify_all();
  /* Every piece not yet taken is taken here; then only pieces running on other threads are waited for. */
  p.take(*j);
  std::unique_lock lock(p.mutex);
  p.done.wait(lock, [&] { return j->left.load() == 0; });
  p.nested.erase(std::find(p.nested.begin(), p.nested.end(), j));
}

}  // namespace oanim
