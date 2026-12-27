#pragma once

/* Sockets for the two small servers (wm/remote.cc, wm/ipad_server.cc), under Winsock's names on both systems.
 * Include it before anything that brings in windows.h. */

#include <cstdint>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <sys/socket.h>
#  include <sys/time.h>
#  include <unistd.h>
#endif

namespace oanim {

#ifdef _WIN32

using NetLength = int;

inline bool net_start()
{
  WSADATA wsa;
  return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
}
inline void net_stop()
{
  WSACleanup();
}
/* Closes a socket, ending whatever another thread is waiting for on it. */
inline void net_close(SOCKET s)
{
  closesocket(s);
}
/* Ends both ways of a connection, its reader and writer finding it closed. */
inline void net_hang_up(SOCKET s)
{
  shutdown(s, SD_BOTH);
}
inline int net_send(SOCKET s, const char *data, int size)
{
  return send(s, data, size, 0);
}
/* No other program may take over the port while it is ours. */
inline void net_own_port(SOCKET s)
{
  BOOL exclusive = TRUE;
  setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&exclusive), sizeof(exclusive));
}
/* How long a read waits (milliseconds; 0: for ever). */
inline void net_read_timeout(SOCKET s, int milliseconds)
{
  DWORD timeout = DWORD(milliseconds);
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
}

#else

using SOCKET = int;
using NetLength = socklen_t;
inline constexpr SOCKET INVALID_SOCKET = -1;

inline bool net_start()
{
  return true;
}
inline void net_stop() {}
inline void net_close(SOCKET s)
{
  /* Closing alone leaves another thread waiting in accept or recv for good. */
  shutdown(s, SHUT_RDWR);
  close(s);
}
inline void net_hang_up(SOCKET s)
{
  shutdown(s, SHUT_RDWR);
}
inline int net_send(SOCKET s, const char *data, int size)
{
  /* A connection gone is an error to return, not a signal that ends the app. */
#  ifdef __APPLE__
  /* (Asked of the socket there, not of each send.) */
  int on = 1;
  setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
  return int(send(s, data, size_t(size), 0));
#  else
  return int(send(s, data, size_t(size), MSG_NOSIGNAL));
#  endif
}
inline void net_own_port(SOCKET s)
{
  /* A port listened on is nobody else's here; this only lets one just given up be taken again at once. */
  int reuse = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
}
inline void net_read_timeout(SOCKET s, int milliseconds)
{
  timeval timeout{};
  timeout.tv_sec = milliseconds / 1000;
  timeout.tv_usec = (milliseconds % 1000) * 1000;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
}

#endif

/* Small messages go at once rather than waiting to fill a packet. */
inline void net_no_delay(SOCKET s)
{
  int on = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&on), sizeof(on));
}

}  // namespace oanim
