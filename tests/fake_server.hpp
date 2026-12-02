// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// A made-up server on 127.0.0.1 for libtfnet's connections. It answers the
// handshake on a thread of its own, since a connection's constructor waits
// for it, and then the test drives it: it sends net messages with the
// server side of a tfnet::Channel and reads what the client sends.
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "tfdemo/client_messages.hpp"
#include "tfdemo/connectionless.hpp"
#include "tfdemo/messages.hpp"
#include "tfdemo/netchan.hpp"
#include "tfnet/channel.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace fake {

// The challenge the server hands out; its packets carry it.
inline constexpr std::uint32_t kServerChallenge = 0x0BADC0DE;
// The anonymous game server SteamID a server on sv_lan 1 sends.
inline constexpr std::uint64_t kServerSteamId = 90071996842377216ull;

// What a Steam challenge says of the server: not secure (sv_lan 1), secure
// (VAC secured, as a server on sv_lan 0 once logged on to Steam), or
// nothing, its SteamID and secure byte left out.
enum class Security : std::uint8_t { NotSecure, Secure, Unknown };

// A UDP socket bound to a port of its own on 127.0.0.1. It answers the
// address the last datagram came from.
class ServerSocket {
public:
	ServerSocket() {
#if defined(_WIN32)
		static const struct Winsock {
			Winsock() {
				WSADATA data;
				(void)WSAStartup(MAKEWORD(2, 2), &data);
			}
		} winsock;
		(void)winsock;
#endif
		handle_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (handle_ == kNoSocket) {
			throw std::runtime_error("the fake server has no socket");
		}
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port = 0;
		socklen_t length = sizeof(address);
		if (::bind(handle_, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 ||
			::getsockname(handle_, reinterpret_cast<sockaddr *>(&address), &length) != 0) {
			close();
			throw std::runtime_error("the fake server cannot bind 127.0.0.1");
		}
		port_ = ntohs(address.sin_port);
	}
	~ServerSocket() { close(); }
	ServerSocket(const ServerSocket &) = delete;
	ServerSocket &operator=(const ServerSocket &) = delete;

	std::uint16_t port() const noexcept { return port_; }

	// The next datagram, waiting at most `timeout`; nothing when none came.
	std::optional<std::vector<std::uint8_t>> receive(std::chrono::milliseconds timeout) {
#if defined(_WIN32)
		WSAPOLLFD entry{};
		entry.fd = handle_;
		entry.events = POLLRDNORM;
		const int ready = WSAPoll(&entry, 1, static_cast<int>(timeout.count()));
#else
		pollfd entry{};
		entry.fd = handle_;
		entry.events = POLLIN;
		const int ready = ::poll(&entry, 1, static_cast<int>(timeout.count()));
#endif
		if (ready <= 0) {
			return std::nullopt;
		}
		std::vector<std::uint8_t> buffer(65536);
		socklen_t length = sizeof(peer_);
		const auto received = ::recvfrom(handle_, reinterpret_cast<char *>(buffer.data()),
			static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr *>(&peer_), &length);
		if (received < 0) {
			return std::nullopt;
		}
		buffer.resize(static_cast<std::size_t>(received));
		return buffer;
	}

	// Sends to the address of the last datagram received.
	void send(const std::vector<std::uint8_t> &datagram) {
		(void)::sendto(handle_, reinterpret_cast<const char *>(datagram.data()), static_cast<int>(datagram.size()), 0,
			reinterpret_cast<const sockaddr *>(&peer_), sizeof(peer_));
	}

private:
#if defined(_WIN32)
	using Native = SOCKET;
	static constexpr Native kNoSocket = INVALID_SOCKET;
	void close() noexcept {
		if (handle_ != kNoSocket) {
			closesocket(handle_);
			handle_ = kNoSocket;
		}
	}
#else
	using Native = int;
	static constexpr Native kNoSocket = -1;
	void close() noexcept {
		if (handle_ != kNoSocket) {
			::close(handle_);
			handle_ = kNoSocket;
		}
	}
#endif

	Native handle_ = kNoSocket;
	std::uint16_t port_ = 0;
	sockaddr_in peer_{};
};

// A server that accepts one client: it answers the challenge request and
// the connect (accept(), on a thread), then exchanges netchan packets with
// it (queue, transmit, receive). With AuthProtocol::Steam its challenge
// says what `security` gives.
class Server {
public:
	explicit Server(
		tfdemo::AuthProtocol auth = tfdemo::AuthProtocol::HashedCdKey, Security security = Security::NotSecure)
		: auth_(auth), security_(security) {}
	~Server() { stop(); }
	Server(const Server &) = delete;
	Server &operator=(const Server &) = delete;

	// "127.0.0.1:port", for ConnectOptions::address.
	std::string address() const { return "127.0.0.1:" + std::to_string(socket_.port()); }

	// Answers the handshake on a thread until the client's connect arrived,
	// for 10 seconds at most.
	void accept() {
		handshake_ = std::thread([this] { accepted_ = answer_handshake(); });
	}

	// Ends the handshake's thread without waiting for a connect.
	void stop() {
		stopped_ = true;
		join();
	}

	// Waits for the handshake's thread; whether the client connected.
	bool join() {
		if (handshake_.joinable()) {
			handshake_.join();
		}
		return accepted_;
	}

	// The connect the client sent.
	const tfdemo::ConnectRequest &connect_request() const noexcept { return connect_request_; }

	// A message for the client, sent reliably from the next transmit() on.
	void queue(const tfdemo::Message &message) {
		tfdemo::BitWriter writer;
		tfdemo::write_message(writer, message, tfdemo::kNetworkProtocol);
		channel_.queue_reliable(writer);
	}

	// Sends a packet: the reliable data that is due, then these messages.
	void transmit(const std::vector<tfdemo::Message> &unreliable = {}) {
		tfdemo::BitWriter writer;
		for (const tfdemo::Message &message : unreliable) {
			tfdemo::write_message(writer, message, tfdemo::kNetworkProtocol);
		}
		socket_.send(channel_.transmit(writer.stream()));
	}

	// The client messages of the packets that arrive within `timeout`, or
	// until none waits once one arrived.
	std::vector<tfdemo::ClientMessage> receive(std::chrono::milliseconds timeout) {
		std::vector<tfdemo::ClientMessage> messages;
		for (auto datagram = socket_.receive(timeout); datagram; datagram = socket_.receive({})) {
			if (tfdemo::datagram_kind(datagram->data(), datagram->size()) != tfdemo::DatagramKind::Netchan) {
				continue;
			}
			const auto result = channel_.receive(tfdemo::Bytes::copy(datagram->data(), datagram->size()));
			const auto *packet = std::get_if<tfdemo::ReceivedPacket>(&result);
			if (!packet) {
				continue;
			}
			for (const tfdemo::ReliableTransfer &transfer : packet->transfers) {
				read_messages(tfdemo::BitStream(transfer.data), messages);
			}
			read_messages(packet->messages, messages);
		}
		return messages;
	}

private:
	static void read_messages(tfdemo::BitStream stream, std::vector<tfdemo::ClientMessage> &messages) {
		while (stream.bits_left() >= tfdemo::kMessageTypeBits) {
			const tfdemo::ClientMessageType type = tfdemo::read_client_message_type(stream);
			messages.push_back(tfdemo::read_client_message(type, stream, tfdemo::kNetworkProtocol));
		}
	}

	// The connect challenge; one of Security::Unknown ends its Steam data
	// after the key size, as a challenge too short for the SteamID.
	std::vector<std::uint8_t> challenge_for(std::uint32_t client_challenge) const {
		std::vector<std::uint8_t> bytes = tfdemo::write_connectionless(tfdemo::ConnectChallenge{
			kServerChallenge, client_challenge, auth_, kServerSteamId, security_ == Security::Secure});
		if (auth_ == tfdemo::AuthProtocol::Steam && security_ == Security::Unknown) {
			// The header, kind, magic, both challenges, auth protocol and key
			// size come first; then the SteamID (8 bytes) and secure (1).
			constexpr std::ptrdiff_t kSteamIdAt = 4 + 1 + 4 + 4 + 4 + 4 + 2;
			bytes.erase(bytes.begin() + kSteamIdAt, bytes.begin() + kSteamIdAt + 9);
		}
		return bytes;
	}

	bool answer_handshake() {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!stopped_ && std::chrono::steady_clock::now() < deadline) {
			const auto datagram = socket_.receive(std::chrono::milliseconds(50));
			if (!datagram ||
				tfdemo::datagram_kind(datagram->data(), datagram->size()) != tfdemo::DatagramKind::Connectionless) {
				continue;
			}
			tfdemo::ConnectionlessPacket packet;
			try {
				packet = tfdemo::read_connectionless(datagram->data(), datagram->size());
			} catch (const tfdemo::ParseError &) {
				continue;
			}
			if (const auto *get = std::get_if<tfdemo::GetChallenge>(&packet)) {
				socket_.send(challenge_for(get->client_challenge));
			} else if (const auto *connect = std::get_if<tfdemo::ConnectRequest>(&packet)) {
				connect_request_ = *connect;
				socket_.send(tfdemo::write_connectionless(tfdemo::ConnectionAccepted{connect->client_challenge}));
				return true;
			}
		}
		return false;
	}

	tfdemo::AuthProtocol auth_;
	Security security_;
	std::atomic<bool> stopped_{false};
	ServerSocket socket_;
	tfnet::Channel channel_{kServerChallenge};
	tfdemo::ConnectRequest connect_request_;
	bool accepted_ = false;
	std::thread handshake_;
};

}  // namespace fake
