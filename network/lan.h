// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef UXPLAY_NETWORK_LAN_H
#define UXPLAY_NETWORK_LAN_H
#include <string>
#include <vector>

namespace uxplay_network {
struct LanIpv4 {
    std::string interface, address;
    bool wired, active;
};
// Select one active physical Ethernet interface with a private IPv4 address.
// A DHCP lease is sufficient; no gateway or particular subnet is required.
LanIpv4 select_lan_ipv4(const std::vector<LanIpv4> &rows);
LanIpv4 discover_lan_ipv4();
}
#endif
