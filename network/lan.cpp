// SPDX-License-Identifier: GPL-3.0-or-later
#include "lan.h"
#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/stat.h>
#endif
#ifdef __APPLE__
#include <SystemConfiguration/SystemConfiguration.h>
#endif

namespace uxplay_network {
static bool private_ipv4(const std::string &text) {
    in_addr address = {};
    if (inet_pton(AF_INET, text.c_str(), &address) != 1) return false;
    const auto value = ntohl(address.s_addr);
    return (value & 0xff000000u) == 0x0a000000u ||
           (value & 0xfff00000u) == 0xac100000u ||
           (value & 0xffff0000u) == 0xc0a80000u;
}

LanIpv4 select_lan_ipv4(const std::vector<LanIpv4> &rows) {
    std::vector<LanIpv4> candidates;
    for (const auto &row : rows) {
        if (!row.wired || !row.active || !private_ipv4(row.address)) continue;
        if (std::none_of(candidates.begin(), candidates.end(), [&](const LanIpv4 &other) {
                return other.interface == row.interface && other.address == row.address;
            })) candidates.push_back(row);
    }
    if (candidates.empty()) {
        throw std::runtime_error("--bind-lan: no active physical Ethernet interface with a private IPv4 address. "
            "Connect the phone LAN and wait for DHCP, or configure a manual address. Wi-Fi is not selected.");
    }
    if (candidates.size() != 1) {
        std::string message = "--bind-lan: multiple wired LAN addresses:";
        for (const auto &row : candidates) message += " " + row.interface + "=" + row.address;
        throw std::runtime_error(message + ". Select one with -bind IP or -bind IFACE instead.");
    }
    return candidates.front();
}

#ifndef _WIN32
static bool ethernet(const std::string &name, const std::set<std::string> &mac_ports) {
#ifdef __APPLE__
    return mac_ports.count(name) != 0;
#elif defined(__linux__)
    (void)mac_ports;
    const std::string path = "/sys/class/net/" + name + "/";
    struct stat status;
    const auto exists = [&](const char *entry) { return stat((path + entry).c_str(), &status) == 0; };
    unsigned int type = 0;
    std::ifstream(path + "type") >> type;
    // ARPHRD_ETHER plus a physical device link; exclude Wi-Fi and ports managed
    // by a bridge/bond. VLANs, bridges and tunnels have no physical device link.
    return type == 1 && exists("device") && !exists("wireless") &&
           !exists("phy80211") && !exists("master");
#else
    (void)name; (void)mac_ports;
    return false;
#endif
}
#endif

LanIpv4 discover_lan_ipv4() {
#if !defined(__APPLE__) && !defined(__linux__)
    throw std::runtime_error("--bind-lan is supported on macOS and Linux.");
#else
    std::set<std::string> mac_ports;
#ifdef __APPLE__
    const auto interfaces = SCNetworkInterfaceCopyAll();
    if (!interfaces) throw std::runtime_error("--bind-lan: cannot identify macOS network interfaces");
    for (CFIndex i = 0; i < CFArrayGetCount(interfaces); ++i) {
        auto port = static_cast<SCNetworkInterfaceRef>(CFArrayGetValueAtIndex(interfaces, i));
        auto type = SCNetworkInterfaceGetInterfaceType(port);
        auto name = SCNetworkInterfaceGetBSDName(port);
        char buffer[256];
        if (type && name && CFEqual(type, kSCNetworkInterfaceTypeEthernet) &&
            CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingUTF8))
            mac_ports.emplace(buffer);
    }
    CFRelease(interfaces);
#endif
    ifaddrs *list = nullptr;
    if (getifaddrs(&list)) throw std::runtime_error("--bind-lan: cannot read interface IPv4 addresses");
    std::vector<LanIpv4> rows;
    for (auto *item = list; item; item = item->ifa_next) {
        if (!item->ifa_addr || item->ifa_addr->sa_family != AF_INET ||
            (item->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) continue;
        char address[INET_ADDRSTRLEN];
        const auto *ipv4 = reinterpret_cast<const sockaddr_in *>(item->ifa_addr);
        if (inet_ntop(AF_INET, &ipv4->sin_addr, address, sizeof(address)))
            rows.push_back({item->ifa_name, address, ethernet(item->ifa_name, mac_ports),
                bool((item->ifa_flags & IFF_UP) && (item->ifa_flags & IFF_RUNNING))});
    }
    freeifaddrs(list);
    return select_lan_ipv4(rows);
#endif
}
}
