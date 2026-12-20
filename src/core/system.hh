#pragma once

/* Small things the C library gives under another name on each system. */

#include <ctime>

#ifdef _WIN32
#  include <process.h>
#else
#  include <unistd.h>
#endif

namespace oanim {

/* `t` by this computer's clock and calendar. */
inline std::tm local_time(std::time_t t)
{
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &t);
#else
  localtime_r(&t, &local);
#endif
  return local;
}

inline unsigned long process_id()
{
#ifdef _WIN32
  return static_cast<unsigned long>(_getpid());
#else
  return static_cast<unsigned long>(getpid());
#endif
}

}  // namespace oanim
