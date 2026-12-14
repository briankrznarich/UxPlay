// SPDX-License-Identifier: GPL-3.0-or-later
#include "../lan.h"
#include <iostream>
#include <stdexcept>
using namespace uxplay_network;
static void check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
template<class F> void rejects(F run, const std::string &message) {
    try { run(); } catch (const std::runtime_error &error) {
        check(std::string(error.what()).find(message) != std::string::npos, "Wrong selection diagnostic");
        return;
    }
    throw std::runtime_error("Ambiguous or unavailable LAN was accepted");
}
int main() {
    try {
        const LanIpv4 wifi{"en0", "192.168.1.12", false, true};
        const LanIpv4 lan{"en7", "10.43.17.31", true, true};
        const LanIpv4 second{"en8", "172.20.4.10", true, true};
        const LanIpv4 vpn{"utun4", "10.0.0.8", false, true};
        const auto selected = select_lan_ipv4({wifi, vpn, lan});
        check(selected.interface == "en7" && selected.address == lan.address, "Wired address not selected");
        check(select_lan_ipv4({lan, wifi}).address == lan.address, "Selection depends on inventory order");
        check(select_lan_ipv4({lan, lan}).address == lan.address, "Duplicate interface records are ambiguous");
        rejects([&] { select_lan_ipv4({wifi, vpn}); }, "no active physical Ethernet");
        rejects([&] { select_lan_ipv4({lan, second}); }, "en8=172.20.4.10");
        auto alias = lan; alias.address = "10.43.17.32";
        rejects([&] { select_lan_ipv4({lan, alias}); }, "multiple wired LAN addresses");
        auto changed = lan; changed.address = "10.43.19.75";
        check(select_lan_ipv4({wifi, changed}).address == changed.address, "A previous DHCP lease was reused");
        auto down = lan; down.active = false;
        rejects([&] { select_lan_ipv4({wifi, down}); }, "no active physical Ethernet");
        for (const auto &ip : {"127.0.0.1", "169.254.1.2", "8.8.8.8", "172.15.0.1", "172.32.0.1", "0.0.0.0", "invalid"}) {
            auto rejected = lan; rejected.address = ip;
            rejects([&] { select_lan_ipv4({rejected}); }, "no active physical Ethernet");
        }
        for (const auto &ip : {"10.1.2.3", "172.16.0.1", "172.31.255.1", "192.168.90.1"}) {
            auto accepted = lan; accepted.address = ip;
            check(select_lan_ipv4({accepted}).address == ip, "Private LAN range rejected");
        }
        std::cout << "PASS wired LAN selection, Wi-Fi exclusion, DHCP changes and ambiguous interfaces\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
