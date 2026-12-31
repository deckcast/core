// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/net/datagram_socket.hpp>

#include "native_socket.hpp"

#if defined(_WIN32)
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

#include <algorithm>
#include <charconv>
#include <system_error>
#include <thread>
#include <utility>

namespace dc::net {

using namespace detail;  // The sockets of the system: Native, set_blocking() and socket_error().

namespace {

/// Converts an address for the system.
sockaddr_in to_native(const Endpoint& endpoint) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_port = htons(endpoint.port);
    out.sin_addr.s_addr = htonl(endpoint.address);
    return out;
}

/// Reads an IPv4 address of the system.
u32 address_of(const sockaddr* address) {
    return ntohl(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr);
}

/// Sets an option of a socket.
template <class Value>
bool set_option(Native s, int level, int name, const Value& value) {
    return setsockopt(s, level, name, reinterpret_cast<const char*>(&value), static_cast<AddressSize>(sizeof value)) ==
           0;
}

/// Lets more than one program use the port of a socket. macOS needs a second option for this, and all the programs of a
/// port must use the same one.
void share_port(Native s) {
    (void)set_option(s, SOL_SOCKET, SO_REUSEADDR, int{1});
#if defined(__APPLE__)
    (void)set_option(s, SOL_SOCKET, SO_REUSEPORT, int{1});
#endif
}

}  // namespace

#if defined(_WIN32)

/// Asks the IP helper of Windows. The list can grow between two calls, so the function tries again.
std::vector<LocalInterface> local_interfaces(bool loopback) {
    std::vector<LocalInterface> out;
    std::vector<u64> memory(2048);  // u64, because the structures need its alignment.
    const auto list = [&memory] { return reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data()); };
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && result == ERROR_BUFFER_OVERFLOW; ++i) {
        auto size = static_cast<ULONG>(memory.size() * sizeof(u64));
        result = GetAdaptersAddresses(AF_INET, flags, nullptr, list(), &size);
        if (result == ERROR_BUFFER_OVERFLOW) {
            memory.resize(size / sizeof(u64) + 1024);
        }
    }
    if (result != NO_ERROR) {
        return out;
    }
    for (const IP_ADAPTER_ADDRESSES* adapter = list(); adapter != nullptr; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) != loopback) {
            continue;
        }
        for (const auto* a = adapter->FirstUnicastAddress; a != nullptr; a = a->Next) {
            const u32 bits = std::min<u32>(a->OnLinkPrefixLength, 32);
            out.push_back({address_of(a->Address.lpSockaddr), bits == 0 ? 0 : ~u32{0} << (32 - bits)});
        }
    }
    return out;
}

#else

/// Reads the list of the system.
std::vector<LocalInterface> local_interfaces(bool loopback) {
    std::vector<LocalInterface> out;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) {
        return out;
    }
    for (const ifaddrs* i = list; i != nullptr; i = i->ifa_next) {
        const bool usable = i->ifa_addr != nullptr && i->ifa_netmask != nullptr && i->ifa_addr->sa_family == AF_INET &&
                            (i->ifa_flags & IFF_UP) != 0;
        if (usable && ((i->ifa_flags & IFF_LOOPBACK) != 0) == loopback) {
            out.push_back({address_of(i->ifa_addr), address_of(i->ifa_netmask)});
        }
    }
    freeifaddrs(list);
    return out;
}

#endif

/// A UDP socket with a target only selects the way. 192.0.2.1 is an address for documents, which no computer has.
u32 outgoing_address() {
    if (!start_sockets()) {
        return 0;
    }
    const Native s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (!is_valid(s)) {
        return 0;
    }
    const sockaddr_in target = to_native({0xc0000201U, 9});
    sockaddr_in own{};
    auto size = static_cast<AddressSize>(sizeof own);
    const bool found =
        ::connect(s, reinterpret_cast<const sockaddr*>(&target), static_cast<AddressSize>(sizeof target)) == 0 &&
        ::getsockname(s, reinterpret_cast<sockaddr*>(&own), &size) == 0;
    close_native(s);
    return found ? address_of(reinterpret_cast<const sockaddr*>(&own)) : 0;
}

/// Writes the four bytes.
std::string ipv4_text(u32 address) {
    std::string out;
    for (const u32 shift : {24U, 16U, 8U, 0U}) {
        out += std::to_string((address >> shift) & 0xFFU);
        out += shift == 0 ? "" : ".";
    }
    return out;
}

/// Reads four numbers with no other characters. A number with a zero at the start is not clear, because some programs
/// read it as an octal number.
std::optional<u32> parse_ipv4(std::string_view text) noexcept {
    u32 out = 0;
    const char* at = text.data();
    const char* const end = at + text.size();
    for (int part = 0; part < 4; ++part) {
        if (part > 0 && (at == end || *at++ != '.')) {
            return std::nullopt;
        }
        u8 value = 0;
        const auto [next, error] = std::from_chars(at, end, value);
        if (error != std::errc{} || (next - at > 1 && *at == '0')) {
            return std::nullopt;
        }
        out = (out << 8U) | value;
        at = next;
    }
    return at == end ? std::optional(out) : std::nullopt;
}

/// Closes the socket.
DatagramSocket::~DatagramSocket() {
    if (handle_ != invalid) {
        close_native(native(handle_));
    }
}

/// Takes the socket of other.
DatagramSocket::DatagramSocket(DatagramSocket&& other) noexcept
    : handle_(std::exchange(other.handle_, invalid)), card_(other.card_) {}

/// Changes the sockets, so that other closes the old one.
DatagramSocket& DatagramSocket::operator=(DatagramSocket&& other) noexcept {
    handle_ = std::exchange(other.handle_, handle_);
    card_ = std::exchange(other.card_, card_);
    return *this;
}

/// Messages to a group go through the interface, and they also reach other programs on this computer.
Result<DatagramSocket> DatagramSocket::make(const LocalInterface& card) {
    if (!start_sockets()) {
        return Error{ErrorCode::io, "The sockets of the system did not start."};
    }
    const Native s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (!is_valid(s)) {
        return socket_error("Could not make a socket");
    }
    DatagramSocket out(stored(s), card);
    set_blocking(s, false);
    in_addr through{};
    through.s_addr = htonl(card.address);
#if defined(_WIN32)
    using Small = DWORD;
#else
    using Small = unsigned char;
#endif
    if (!set_option(s, IPPROTO_IP, IP_MULTICAST_IF, through) ||
        !set_option(s, IPPROTO_IP, IP_MULTICAST_LOOP, Small{1}) ||
        !set_option(s, IPPROTO_IP, IP_MULTICAST_TTL, Small{255})) {
        return socket_error("Could not use multicast on " + ipv4_text(card.address));
    }
    return out;
}

/// Uses the bind function of the system.
Result<void> DatagramSocket::bind_to(const Endpoint& local) const {
    const sockaddr_in address = to_native(local);
    if (::bind(native(handle_), reinterpret_cast<const sockaddr*>(&address),
               static_cast<AddressSize>(sizeof address)) != 0) {
        return socket_error("Could not open the UDP port " + std::to_string(local.port));
    }
    return {};
}

/// Binds to the address of the interface.
Result<DatagramSocket> DatagramSocket::open(const LocalInterface& card) {
    auto socket = make(card);
    if (socket.ok()) {
        if (const auto bound = socket.value().bind_to({card.address, 0}); !bound) {
            return bound.error();
        }
    }
    return socket;
}

/// Shares the port, then joins the group on this interface only.
Result<DatagramSocket> DatagramSocket::open_group(const LocalInterface& card, const Endpoint& group) {
    auto socket = make(card);
    if (!socket.ok()) {
        return socket;
    }
    const Native s = native(socket.value().handle_);
    share_port(s);
#if defined(__linux__)
    // Without this, Linux gives the socket the messages of the groups that other sockets joined on other interfaces.
    (void)set_option(s, IPPROTO_IP, IP_MULTICAST_ALL, int{0});
#endif
    if (const auto bound = socket.value().bind_to({0, group.port}); !bound) {
        return bound.error();
    }
    ip_mreq join{};
    join.imr_multiaddr.s_addr = htonl(group.address);
    join.imr_interface.s_addr = htonl(card.address);
    if (!set_option(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, join)) {
        return socket_error("Could not join the multicast group on " + ipv4_text(card.address));
    }
    return socket;
}

/// Shares the port, because a different program of the same protocol can use it too.
Result<DatagramSocket> DatagramSocket::open_port(u16 port) {
    auto socket = make({});
    if (!socket.ok()) {
        return socket;
    }
    const Native s = native(socket.value().handle_);
    if (!set_option(s, SOL_SOCKET, SO_BROADCAST, int{1})) {
        return socket_error("Could not use broadcast messages");
    }
    if (port != 0) {
        share_port(s);
    }
    if (const auto bound = socket.value().bind_to({0, port}); !bound) {
        return bound.error();
    }
    return socket;
}

/// Asks the system, because it selects a free port.
u16 DatagramSocket::port() const noexcept {
    sockaddr_in own{};
    auto size = static_cast<AddressSize>(sizeof own);
    return ::getsockname(native(handle_), reinterpret_cast<sockaddr*>(&own), &size) == 0 ? ntohs(own.sin_port) : 0;
}

/// A message goes out complete or not at all.
Result<void> DatagramSocket::send(const Endpoint& to, std::span<const u8> data) const {
    const sockaddr_in address = to_native(to);
#if defined(_WIN32)
    const int size = static_cast<int>(data.size());
#else
    const usize size = data.size();
#endif
    if (::sendto(native(handle_), reinterpret_cast<const char*>(data.data()), size, 0,
                 reinterpret_cast<const sockaddr*>(&address), static_cast<AddressSize>(sizeof address)) < 0) {
        return socket_error("Could not send to " + ipv4_text(to.address));
    }
    return {};
}

/// A failure is the same as no message. For example, Windows reports here that an earlier message did not arrive.
std::span<const u8> DatagramSocket::receive(std::span<u8> buffer, Endpoint& from) const {
    sockaddr_in address{};
    auto address_size = static_cast<AddressSize>(sizeof address);
#if defined(_WIN32)
    const int size = static_cast<int>(buffer.size());
#else
    const usize size = buffer.size();
#endif
    const auto n = ::recvfrom(native(handle_), reinterpret_cast<char*>(buffer.data()), size, 0,
                              reinterpret_cast<sockaddr*>(&address), &address_size);
    if (n <= 0) {
        return {};
    }
    from = {ntohl(address.sin_addr.s_addr), ntohs(address.sin_port)};
    return buffer.first(static_cast<usize>(n));
}

/// Uses the poll function of the system. With no socket, it sleeps.
void DatagramSocket::wait(std::span<const DatagramSocket> sockets, std::chrono::milliseconds time) {
    if (sockets.empty()) {
        std::this_thread::sleep_for(time);
        return;
    }
#if defined(_WIN32)
    std::vector<WSAPOLLFD> list(sockets.size());
#else
    std::vector<pollfd> list(sockets.size());
#endif
    std::ranges::transform(sockets, list.begin(), [](const DatagramSocket& s) {
        auto entry = decltype(list)::value_type{};
        entry.fd = native(s.handle_);
        entry.events = POLLIN;
        return entry;
    });
    const int timeout = to_poll_timeout(static_cast<u32>(std::max<s64>(time.count(), 0)));
#if defined(_WIN32)
    (void)WSAPoll(list.data(), static_cast<ULONG>(list.size()), timeout);
#else
    (void)::poll(list.data(), static_cast<nfds_t>(list.size()), timeout);
#endif
}

}  // namespace dc::net
