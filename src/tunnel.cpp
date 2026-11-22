// SPDX-License-Identifier: GPL-2.0-or-later
#include "tunnel.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace now {

namespace {
constexpr const char* kTunName = "wbn0";

bool set_addr(int s, unsigned long req, const char* ip, std::string* err, const char* what) {
  ifreq r{};
  std::strncpy(r.ifr_name, kTunName, IFNAMSIZ - 1);
  auto* a = reinterpret_cast<sockaddr_in*>(&r.ifr_addr);
  a->sin_family = AF_INET;
  inet_pton(AF_INET, ip, &a->sin_addr);
  if (ioctl(s, req, &r) == 0) return true;
  *err = std::string("tun: ") + what + ": " + std::strerror(errno);
  return false;
}
}  // namespace

int open_tun(uint8_t role, std::string* err) {
  const int fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    *err = std::string("tun: /dev/net/tun: ") + std::strerror(errno);
    return -1;
  }
  ifreq r{};
  r.ifr_flags = IFF_TUN | IFF_NO_PI;
  std::strncpy(r.ifr_name, kTunName, IFNAMSIZ - 1);
  if (ioctl(fd, TUNSETIFF, &r) != 0) {
    *err = std::string("tun: TUNSETIFF: ") + std::strerror(errno);
    close(fd);
    return -1;
  }
  // IPv6 off before the link goes up, so it never gets a link-local address.
  if (FILE* f = std::fopen("/proc/sys/net/ipv6/conf/wbn0/disable_ipv6", "w")) {
    std::fputs("1", f);
    std::fclose(f);
  }
  const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  bool ok = s >= 0 && set_addr(s, SIOCSIFADDR, role ? "10.5.0.2" : "10.5.0.1", err, "address") &&
            set_addr(s, SIOCSIFNETMASK, "255.255.255.252", err, "netmask");
  if (ok) {
    std::memset(&r, 0, sizeof r);
    std::strncpy(r.ifr_name, kTunName, IFNAMSIZ - 1);
    r.ifr_mtu = int(kTunMtu);
    ok = ioctl(s, SIOCSIFMTU, &r) == 0;
    if (ok) ok = ioctl(s, SIOCGIFFLAGS, &r) == 0;
    // No multicast: discovery daemons (mDNS, LLMNR) would otherwise chatter
    // over the point-to-point link and spend control airtime.
    r.ifr_flags = short((r.ifr_flags | IFF_UP | IFF_RUNNING) & ~IFF_MULTICAST);
    if (ok) ok = ioctl(s, SIOCSIFFLAGS, &r) == 0;
    if (!ok) *err = std::string("tun: mtu/up: ") + std::strerror(errno);
  } else if (s < 0) {
    *err = std::string("tun: socket: ") + std::strerror(errno);
  }
  if (s >= 0) close(s);
  if (!ok) {
    close(fd);
    return -1;
  }
  return fd;
}

}  // namespace now
