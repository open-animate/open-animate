#pragma once

/* A decimal number read from text whatever the locale, as std::from_chars does; a Mac's C++ library reads only whole
 * numbers that way before macOS 26. */

#include <charconv>
#include <string>

#ifdef __APPLE__
#  include <cstdlib>
#  include <xlocale.h>
#endif

namespace oanim {

inline std::from_chars_result number_from_text(const char *at, const char *end, float &r_value)
{
#ifdef __APPLE__
  const std::string text(at, end);
  if (text.empty() || text[0] == ' ' || text[0] == '+') {
    return {at, std::errc::invalid_argument};
  }
  char *stop = nullptr;
  const float value = strtof_l(text.c_str(), &stop, nullptr);
  if (stop == text.c_str()) {
    return {at, std::errc::invalid_argument};
  }
  r_value = value;
  return {at + (stop - text.c_str()), std::errc()};
#else
  return std::from_chars(at, end, r_value);
#endif
}

}  // namespace oanim
