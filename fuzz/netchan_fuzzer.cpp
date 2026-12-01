// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// Reads the input as a datagram of a live connection: a connectionless
// packet, a split part, a compressed datagram or a netchan packet, whose
// messages are then read as client messages. Every connectionless packet
// and client message read is written, read back and written again, and the
// two writes must be the same. A ParseError is the expected answer to bad
// input; anything else (a write that does not read back or writes other
// bytes, a crash, a sanitizer report, another exception) is a finding.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "tfdemo/client_messages.hpp"
#include "tfdemo/connectionless.hpp"
#include "tfdemo/netchan.hpp"

namespace {

constexpr int kProtocol = 24;

[[noreturn]] void finding(const char *what, const char *detail) {
	(void)std::fprintf(stderr, "netchan_fuzzer: %s: %s\n", what, detail);
	std::abort();
}

void check_connectionless(const tfdemo::ConnectionlessPacket &packet) {
	using namespace tfdemo;
	std::vector<std::uint8_t> first;
	try {
		first = write_connectionless(packet);
	} catch (const ParseError &) {
		return;  // a value the reader took that the writer refuses
	}
	std::vector<std::uint8_t> second;
	try {
		second = write_connectionless(read_connectionless(first.data(), first.size()));
	} catch (const ParseError &error) {
		finding("connectionless", error.what());
	}
	if (first != second) {
		finding("connectionless", "read back, it writes other bytes");
	}
}

void check_client_message(const tfdemo::ClientMessage &message) {
	using namespace tfdemo;
	BitWriter first;
	try {
		write_client_message(first, message, kProtocol);
	} catch (const ParseError &) {
		return;
	}
	BitWriter second;
	try {
		BitStream written = first.stream();
		const ClientMessageType type = read_client_message_type(written);
		write_client_message(second, read_client_message(type, written, kProtocol), kProtocol);
	} catch (const ParseError &error) {
		finding(to_string(client_message_type(message)), error.what());
	}
	if (first.bit_count() != second.bit_count() || first.bytes() != second.bytes()) {
		finding(to_string(client_message_type(message)), "read back, it writes other bits");
	}
}

void read_client_messages(tfdemo::BitStream stream) {
	using namespace tfdemo;
	while (stream.bits_left() >= kMessageTypeBits) {
		const ClientMessageType type = read_client_message_type(stream);
		const ClientMessage message = read_client_message(type, stream, kProtocol);
		check_client_message(message);
		if (const auto *move = std::get_if<MoveMessage>(&message)) {
			read_move_commands(*move);
		}
	}
}

void read_datagram(const std::uint8_t *data, std::size_t size) {
	using namespace tfdemo;
	switch (datagram_kind(data, size)) {
	case DatagramKind::Connectionless: check_connectionless(read_connectionless(data, size)); break;
	case DatagramKind::SplitPart: SplitReassembler().add(read_split_part(data, size)); break;
	case DatagramKind::Compressed: {
		const std::vector<std::uint8_t> inner = decompress_datagram(data, size);
		read_datagram(inner.data(), inner.size());
		break;
	}
	case DatagramKind::Netchan: {
		NetchanReceiver receiver;
		const auto result = receiver.receive(Bytes::copy(data, size));
		if (const auto *packet = std::get_if<ReceivedPacket>(&result)) {
			for (const ReliableTransfer &transfer : packet->transfers) {
				read_client_messages(BitStream(transfer.data));
			}
			read_client_messages(packet->messages);
		}
		break;
	}
	}
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
	try {
		read_datagram(data, size);
	} catch (const tfdemo::ParseError &) {
		return 0;  // the answer to bad input
	}
	return 0;
}
