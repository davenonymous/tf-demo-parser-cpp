// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// libtfnet's channel between two ends over a simulated link that loses
// packets, and the decoding of tick-encoded properties.
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "check.hpp"
#include "forged_packets.hpp"
#include "tfdemo/client_messages.hpp"
#include "tfdemo/connectionless.hpp"
#include "tfnet/channel.hpp"
#include "tfnet/connection.hpp"

using namespace tfdemo;

namespace {

// Every message of the transfers and the messages a packet brought.
std::vector<std::string> commands_of(const ReceivedPacket &packet) {
	std::vector<std::string> commands;
	const auto read = [&](BitStream stream) {
		while (stream.bits_left() >= kMessageTypeBits) {
			const MessageType type = read_message_type(stream);
			const Message message = read_message(type, stream, kNetworkProtocol);
			if (const auto *command = std::get_if<StringCmdMessage>(&message)) {
				commands.push_back(command->command);
			}
		}
	};
	for (const ReliableTransfer &transfer : packet.transfers) {
		read(BitStream(transfer.data));
	}
	read(packet.messages);
	return commands;
}

BitWriter command(const std::string &text) {
	BitWriter writer;
	write_client_message(writer, StringCmdMessage{text}, kNetworkProtocol);
	return writer;
}

// Sends packets both ways until the client's reliable data is confirmed,
// losing every packet for which `lost` says so; what the server received.
template <typename Lost>
std::vector<std::string> exchange(tfnet::Channel &client, tfnet::Channel &server, Lost lost, int &rounds) {
	std::vector<std::string> received;
	for (rounds = 0; rounds < 500 && client.has_reliable_data(); ++rounds) {
		const std::vector<std::uint8_t> to_server = client.transmit();
		if (!lost(rounds, true)) {
			const auto result = server.receive(Bytes::copy(to_server.data(), to_server.size()));
			if (const auto *packet = std::get_if<ReceivedPacket>(&result)) {
				const std::vector<std::string> commands = commands_of(*packet);
				received.insert(received.end(), commands.begin(), commands.end());
			}
		}
		const std::vector<std::uint8_t> to_client = server.transmit();
		if (!lost(rounds, false)) {
			client.receive(Bytes::copy(to_client.data(), to_client.size()));
		}
	}
	return received;
}

}  // namespace

TEST(channel_delivers_reliable_data_in_order_over_a_lossy_link) {
	tfnet::Channel client(77);
	tfnet::Channel server(77);
	std::vector<std::string> sent;
	for (int i = 0; i < 300; ++i) {
		// Long enough to need many fragments in all.
		sent.push_back("command " + std::to_string(i) + " " + std::string(40, 'x'));
		client.queue_reliable(command(sent.back()));
		if (i % 100 == 99) {
			// Data queued while earlier data is under way joins the waiting list.
			client.transmit();
		}
	}
	int rounds = 0;
	const std::vector<std::string> received =
		exchange(client, server, [](int round, bool to_server) { return round % (to_server ? 3 : 4) == 1; }, rounds);
	CHECK(!client.has_reliable_data());
	CHECK(received == sent);
	CHECK(rounds < 500);
}

TEST(channel_refuses_acknowledgements_of_data_never_sent) {
	tfnet::Channel client(5);
	tfnet::Channel server(5);
	client.queue_reliable(command("say hi"));
	const std::vector<std::uint8_t> first = client.transmit();  // reliable data on subchannel 0
	server.receive(Bytes::copy(first.data(), first.size()));
	// The server confirms subchannel 0 but claims to have seen nothing of the
	// client: an acknowledgement of a packet sent after the one it acks.
	OutgoingPacket forged;
	forged.sequence = 1;
	forged.ack = 0;
	forged.reliable_state = 1;
	forged.challenge = 5;
	const std::vector<std::uint8_t> datagram = write_netchan_packet(forged);
	const auto result = client.receive(Bytes::copy(datagram.data(), datagram.size()));
	const auto *dropped = std::get_if<DroppedPacket>(&result);
	CHECK(dropped != nullptr && dropped->reason == DropReason::InvalidReliableState);
	CHECK(client.has_reliable_data());
}

// The channel's own check of acknowledgements comes after the receiver's:
// a packet the receiver drops is dropped for the receiver's reason.
TEST(channel_drops_a_packet_without_its_challenge_as_the_receiver_does) {
	tfnet::Channel client(5);
	client.queue_reliable(command("say hi"));
	client.transmit();  // reliable data on subchannel 0
	// A packet with the challenge, which confirms nothing yet.
	OutgoingPacket packet;
	packet.sequence = 1;
	packet.challenge = 5;
	const std::vector<std::uint8_t> first = write_netchan_packet(packet);
	client.receive(Bytes::copy(first.data(), first.size()));
	// Without its challenge, and confirming data of a packet it does not ack.
	packet.sequence = 2;
	packet.reliable_state = 1;
	const std::vector<std::uint8_t> datagram = forged::without_challenge(write_netchan_packet(packet));
	const auto result = client.receive(Bytes::copy(datagram.data(), datagram.size()));
	const auto *dropped = std::get_if<DroppedPacket>(&result);
	CHECK(dropped != nullptr && dropped->reason == DropReason::MissingChallenge);
}

TEST(channel_clear_drops_data_not_yet_sent) {
	tfnet::Channel client(1);
	tfnet::Channel server(1);
	client.queue_reliable(command("lost in the clear"));
	client.clear();
	CHECK(!client.has_reliable_data());
	client.queue_reliable(command("after the clear"));
	int rounds = 0;
	const std::vector<std::string> received = exchange(client, server, [](int, bool) { return false; }, rounds);
	CHECK(received == std::vector<std::string>{"after the clear"});
}

// Data under way when the channel is cleared is not sent again: the other
// end may have it or not, and the subchannel it went on comes back free
// either way, with its bit as the other end has it.
TEST(channel_clear_marks_data_in_flight_dirty) {
	for (const bool delivered : {true, false}) {
		tfnet::Channel client(3);
		tfnet::Channel server(3);
		client.queue_reliable(command("in flight"));
		const std::vector<std::uint8_t> first = client.transmit();  // on subchannel 0
		std::vector<std::string> received;
		if (delivered) {
			const auto result = server.receive(Bytes::copy(first.data(), first.size()));
			received = commands_of(std::get<ReceivedPacket>(result));
		}
		client.clear();
		CHECK(!client.has_reliable_data());
		// Subchannel 0 is busy until the server's answer frees it; then it
		// carries the second command, which the server must take as new.
		for (const char *text : {"after the clear", "and later"}) {
			client.queue_reliable(command(text));
			int rounds = 0;
			const std::vector<std::string> more = exchange(client, server, [](int, bool) { return false; }, rounds);
			received.insert(received.end(), more.begin(), more.end());
			CHECK(rounds < 10);
		}
		const std::vector<std::string> expected = delivered
			? std::vector<std::string>{"in flight", "after the clear", "and later"}
			: std::vector<std::string>{"after the clear", "and later"};
		CHECK(received == expected);
	}
}

TEST(simulation_ticks_decode_as_the_client_does) {
	// SendProxy_SimulationTime: the tick's offset from the network base of the
	// tick the server encodes it at, the frame's.
	const auto encode = [](ServerTick simulated, ServerTick frame, int entity) -> std::int64_t {
		const std::int64_t base = 100 * ((frame - entity % 32) / 100);
		return simulated >= base ? (simulated - base) & 0xff : 0;
	};
	for (const ServerTick frame : {1000, 1099, 1100, 54321, 54390}) {
		for (const int entity : {1, 31, 33, 500}) {
			// Simulated in the frame's tick, or some ticks before it; one before
			// the network base is sent as the base.
			const ServerTick base = 100 * ((frame - entity % 32) / 100);
			for (const ServerTick simulated : {frame, frame - 3, frame - 60}) {
				CHECK_EQUAL(
					tfnet::simulation_tick(encode(simulated, frame, entity), frame, entity), std::max(simulated, base));
			}
		}
	}
}
