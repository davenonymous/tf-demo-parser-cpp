// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tfnet::detail {

// A UDP socket connected to one server: it sends to it and receives only
// from it, without blocking. POSIX sockets, or Winsock on Windows. Failures
// are an Error of kind Network.
class UdpSocket {
public:
	// Resolves "host:port" ("[v6 address]:port" for IPv6) and connects, to
	// the name's IPv4 addresses first.
	explicit UdpSocket(const std::string &address);
	~UdpSocket();
	UdpSocket(UdpSocket &&other) noexcept;
	UdpSocket &operator=(UdpSocket &&other) noexcept;
	UdpSocket(const UdpSocket &) = delete;
	UdpSocket &operator=(const UdpSocket &) = delete;

	// Sends the datagram; a full send buffer drops it, as UDP may.
	void send(const std::vector<std::uint8_t> &datagram);
	// The next datagram, waiting at most `timeout` for it; nothing when none
	// arrived. An Error of kind Network when the server's port is closed
	// (an ICMP port unreachable the system reports on the socket).
	std::optional<std::vector<std::uint8_t>> receive(std::chrono::milliseconds timeout);

	// The server's address as it resolved, for messages.
	const std::string &peer() const noexcept { return peer_; }

private:
	void close() noexcept;

	std::intptr_t handle_;
	std::string peer_;
	std::vector<std::uint8_t> buffer_;
};

}  // namespace tfnet::detail
