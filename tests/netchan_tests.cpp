// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The protocol encoding of live connections: netchan packets, split
// datagrams, connectionless packets, client messages, user commands, the
// send table CRC and the message processor.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "check.hpp"
#include "crc32.hpp"
#include "forged_packets.hpp"
#include "synthetic.hpp"
#include "tfdemo/client_messages.hpp"
#include "tfdemo/connectionless.hpp"
#include "tfdemo/netchan.hpp"
#include "tfdemo/parser.hpp"

using namespace tfdemo;

namespace {

std::vector<std::uint8_t> bytes_of(const std::string &text) {
	return std::vector<std::uint8_t>(text.begin(), text.end());
}

// Messages as a sender puts them behind the reliable data.
BitStream messages_of(const std::vector<Message> &messages) {
	BitWriter writer;
	for (const Message &message : messages) {
		write_message(writer, message, kNetworkProtocol);
	}
	return writer.stream();
}

OutgoingPacket packet_of(std::int32_t sequence, std::uint32_t challenge) {
	OutgoingPacket packet;
	packet.sequence = sequence;
	packet.challenge = challenge;
	return packet;
}

OutgoingChunk chunk_of(const std::vector<std::uint8_t> &data, std::uint32_t start, std::uint32_t count) {
	OutgoingChunk chunk;
	chunk.data = Bytes::copy(data.data(), data.size());
	chunk.start_fragment = start;
	chunk.fragment_count = count;
	return chunk;
}

ReceivedPacket received(std::variant<ReceivedPacket, DroppedPacket> result) {
	if (const auto *dropped = std::get_if<DroppedPacket>(&result)) {
		fail(ErrorKind::State, std::string("the packet was dropped: ") + to_string(dropped->reason));
	}
	return std::get<ReceivedPacket>(std::move(result));
}

std::vector<std::uint8_t> data_of(const Bytes &bytes) {
	return std::vector<std::uint8_t>(bytes.data(), bytes.data() + bytes.size());
}

// Valve's LZSS of literals only: the format's simplest valid form.
std::vector<std::uint8_t> lzss_of_literals(const std::vector<std::uint8_t> &data) {
	std::vector<std::uint8_t> out = {'L', 'Z', 'S', 'S'};
	for (int i = 0; i < 4; ++i) {
		out.push_back(static_cast<std::uint8_t>(data.size() >> (8 * i)));
	}
	// Each command byte announces eight items, a set bit a reference; the
	// reference of count 1 that ends the data is the last item.
	for (std::size_t item = 0; item <= data.size(); item += 8) {
		const std::size_t command_at = out.size();
		out.push_back(0);
		for (std::size_t i = item; i < item + 8 && i <= data.size(); ++i) {
			if (i == data.size()) {
				out[command_at] = static_cast<std::uint8_t>(out[command_at] | (1u << (i - item)));
				out.push_back(0);
				out.push_back(0);
			} else {
				out.push_back(data[i]);
			}
		}
	}
	return out;
}

// The svc_SendTable of DT_Thing, a table of one unsigned 32-bit Int
// m_iValue, as a game server sends it.
SendTableMessage thing_send_table() {
	BitWriter infos;
	infos.write_string("DT_Thing");
	infos.write_bits(1, 10);
	infos.write_bits(static_cast<std::uint32_t>(SendPropType::Int), 5);
	infos.write_string("m_iValue");
	infos.write_bits(SendPropFlag::Unsigned, 16);
	infos.write_float(0.0f);
	infos.write_float(0.0f);
	infos.write_bits(32, 7);
	return SendTableMessage{true, infos.stream()};
}

// What a receiver tells of a datagram: why it dropped it, or nothing.
std::optional<DropReason> drop_of(NetchanReceiver &receiver, const std::vector<std::uint8_t> &datagram) {
	const auto result = receiver.receive(Bytes::copy(datagram.data(), datagram.size()));
	const auto *dropped = std::get_if<DroppedPacket>(&result);
	return dropped ? std::optional<DropReason>(dropped->reason) : std::nullopt;
}

// A packet with one chunk of `data` on the messages stream.
std::vector<std::uint8_t> chunk_packet(std::int32_t sequence, unsigned subchannel,
	const std::vector<std::uint8_t> &data, std::uint32_t start, std::uint32_t count) {
	OutgoingPacket packet = packet_of(sequence, 1);
	packet.subchannel = subchannel;
	packet.chunks[0] = chunk_of(data, start, count);
	return write_netchan_packet(packet);
}

std::vector<std::uint8_t> counting_bytes(std::size_t size) {
	std::vector<std::uint8_t> data(size);
	for (std::size_t i = 0; i < data.size(); ++i) {
		data[i] = static_cast<std::uint8_t>(i * 7);
	}
	return data;
}

}  // namespace

TEST(netchan_packet_round_trip) {
	OutgoingPacket packet = packet_of(7, 0xC0FFEE);
	packet.ack = 3;
	packet.reliable_state = 0x05;
	packet.choked = std::uint8_t{2};
	packet.messages = messages_of({StringCmdMessage{"status"}});
	const std::vector<std::uint8_t> datagram = write_netchan_packet(packet);
	CHECK(datagram.size() >= kMinRoutablePayload);
	CHECK(datagram_kind(datagram.data(), datagram.size()) == DatagramKind::Netchan);

	NetchanReceiver receiver(0xC0FFEE);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	CHECK_EQUAL(got.header.sequence, 7);
	CHECK_EQUAL(got.header.ack, 3);
	CHECK_EQUAL(int(got.header.reliable_state), 5);
	CHECK_EQUAL(int(got.header.choked.value_or(0)), 2);
	CHECK_EQUAL(got.lost_before, 4);  // 1 to 4 lost, 5 and 6 choked
	CHECK(!got.header.has_reliable_data());
	BitStream messages = got.messages;
	CHECK(read_message_type(messages) == MessageType::StringCmd);
	CHECK_EQUAL(
		std::get<StringCmdMessage>(read_message(MessageType::StringCmd, messages, 24)).command, std::string("status"));
	// Only padding is left: net_NOPs and fewer bits than a message type.
	while (messages.bits_left() >= kMessageTypeBits) {
		CHECK(read_message_type(messages) == MessageType::Nop);
	}
	CHECK_EQUAL(receiver.last_sequence(), 7);
}

TEST(netchan_receiver_drops_what_the_engine_drops) {
	NetchanReceiver receiver(42);
	const std::vector<std::uint8_t> first = write_netchan_packet(packet_of(5, 42));
	received(receiver.receive(Bytes::copy(first.data(), first.size())));

	const auto dropped = [&](const std::vector<std::uint8_t> &datagram) {
		const auto result = receiver.receive(Bytes::copy(datagram.data(), datagram.size()));
		const auto *drop = std::get_if<DroppedPacket>(&result);
		return drop ? drop->reason : static_cast<DropReason>(255);
	};
	CHECK(dropped(first) == DropReason::Stale);
	CHECK(dropped(write_netchan_packet(packet_of(6, 43))) == DropReason::WrongChallenge);
	std::vector<std::uint8_t> corrupted = write_netchan_packet(packet_of(6, 42));
	corrupted.back() ^= 0x10;
	CHECK(dropped(corrupted) == DropReason::BadChecksum);
	CHECK_EQUAL(receiver.last_sequence(), 5);
}

TEST(netchan_single_block_flips_the_reliable_state) {
	const std::vector<std::uint8_t> data = bytes_of("reliable messages");
	OutgoingPacket packet = packet_of(1, 9);
	packet.subchannel = 3;
	packet.chunks[0] = chunk_of(data, 0, 1);
	NetchanReceiver receiver(9);
	const std::vector<std::uint8_t> datagram = write_netchan_packet(packet);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	CHECK(got.header.has_reliable_data());
	CHECK_EQUAL(got.transfers.size(), 1u);
	if (!got.transfers.empty()) {
		CHECK(got.transfers[0].stream == TransferStream::Messages);
		CHECK(data_of(got.transfers[0].data) == data);
	}
	CHECK_EQUAL(int(receiver.reliable_state()), 1 << 3);
}

TEST(netchan_fragments_join_across_packets) {
	std::vector<std::uint8_t> data(kFragmentSize * 9 + 17);
	for (std::size_t i = 0; i < data.size(); ++i) {
		data[i] = static_cast<std::uint8_t>(i * 7);
	}
	NetchanReceiver receiver(1);
	const auto send = [&](std::int32_t sequence, unsigned subchannel, std::uint32_t start, std::uint32_t count) {
		OutgoingPacket packet = packet_of(sequence, 1);
		packet.subchannel = subchannel;
		packet.chunks[0] = chunk_of(data, start, count);
		const std::vector<std::uint8_t> datagram = write_netchan_packet(packet);
		return received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	};
	CHECK(send(1, 0, 0, 7).transfers.empty());
	CHECK_EQUAL(receiver.progress(TransferStream::Messages).value_or(std::make_pair(0, 0)).first,
		std::size_t(7 * kFragmentSize));
	const ReceivedPacket last = send(2, 1, 7, 3);
	CHECK_EQUAL(last.transfers.size(), 1u);
	if (!last.transfers.empty()) {
		CHECK(data_of(last.transfers[0].data) == data);
	}
	CHECK_EQUAL(int(receiver.reliable_state()), 0x03);
	CHECK(!receiver.progress(TransferStream::Messages));
}

TEST(netchan_fragment_without_its_start_is_refused) {
	std::vector<std::uint8_t> data(kFragmentSize * 4);
	OutgoingPacket packet = packet_of(1, 1);
	packet.subchannel = 2;
	packet.chunks[0] = chunk_of(data, 2, 2);
	packet.messages = messages_of({StringCmdMessage{"dropped with it"}});
	NetchanReceiver receiver(1);
	const std::vector<std::uint8_t> datagram = write_netchan_packet(packet);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	CHECK(got.reliable_error.has_value());
	CHECK_EQUAL(got.messages.bit_length(), 0u);
	// Not acknowledged: the sender sends the chunk again.
	CHECK_EQUAL(int(receiver.reliable_state()), 0);
	CHECK_EQUAL(receiver.last_sequence(), 1);
}

TEST(netchan_compressed_transfer_is_decompressed) {
	const std::vector<std::uint8_t> data = bytes_of("compressed reliable data, compressed reliable data");
	OutgoingPacket packet = packet_of(1, 1);
	packet.subchannel = 0;
	OutgoingChunk chunk = chunk_of(lzss_of_literals(data), 0, 1);
	chunk.uncompressed_size = static_cast<std::uint32_t>(data.size());
	packet.chunks[0] = chunk;
	NetchanReceiver receiver(1);
	const std::vector<std::uint8_t> datagram = write_netchan_packet(packet);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	CHECK_EQUAL(got.transfers.size(), 1u);
	if (!got.transfers.empty()) {
		CHECK(data_of(got.transfers[0].data) == data);
		CHECK_EQUAL(got.transfers[0].compressed_size.value_or(0), lzss_of_literals(data).size());
	}
}

TEST(netchan_file_transfer_keeps_its_name) {
	const std::vector<std::uint8_t> data = bytes_of("file contents");
	OutgoingPacket packet = packet_of(1, 1);
	packet.subchannel = 0;
	OutgoingChunk chunk = chunk_of(data, 0, 1);
	chunk.file = FileTransferInfo{77, "downloads/a.txt"};
	packet.chunks[1] = chunk;
	NetchanReceiver receiver(1);
	const std::vector<std::uint8_t> datagram = write_netchan_packet(packet);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	CHECK_EQUAL(got.transfers.size(), 1u);
	if (!got.transfers.empty()) {
		CHECK(got.transfers[0].stream == TransferStream::File);
		CHECK_EQUAL(got.transfers[0].file.value_or(FileTransferInfo{}).name, std::string("downloads/a.txt"));
		CHECK(data_of(got.transfers[0].data) == data);
	}
}

TEST(split_datagrams_reassemble_as_the_engine_does) {
	std::vector<std::uint8_t> datagram(3000);
	for (std::size_t i = 0; i < datagram.size(); ++i) {
		datagram[i] = static_cast<std::uint8_t>(i);
	}
	const auto parts = split_datagram(datagram, 11);
	CHECK_EQUAL(parts.size(), 3u);
	SplitReassembler reassembler;
	CHECK(!reassembler.add(read_split_part(parts[2].data(), parts[2].size())));
	CHECK(!reassembler.add(read_split_part(parts[0].data(), parts[0].size())));
	// A part received twice counts once.
	CHECK(!reassembler.add(read_split_part(parts[0].data(), parts[0].size())));
	const auto whole = reassembler.add(read_split_part(parts[1].data(), parts[1].size()));
	CHECK(whole.has_value() && *whole == datagram);

	// A part of a newer sequence abandons the one under way.
	const auto older = split_datagram(datagram, 12);
	const auto newer = split_datagram(datagram, 13);
	CHECK(!reassembler.add(read_split_part(older[0].data(), older[0].size())));
	CHECK(!reassembler.add(read_split_part(newer[0].data(), newer[0].size())));
	CHECK(!reassembler.add(read_split_part(newer[1].data(), newer[1].size())));
	CHECK(reassembler.add(read_split_part(newer[2].data(), newer[2].size())).has_value());

	std::vector<std::uint8_t> bad = parts[0];
	bad[10] = 0x10;  // a split size of 16
	bad[11] = 0x00;
	CHECK_THROWS(read_split_part(bad.data(), bad.size()), ErrorKind::Malformed);
}

TEST(compressed_datagram_is_unwrapped) {
	const std::vector<std::uint8_t> inner = write_netchan_packet(packet_of(1, 1));
	std::vector<std::uint8_t> wrapped = {0xFD, 0xFF, 0xFF, 0xFF};
	const std::vector<std::uint8_t> compressed = lzss_of_literals(inner);
	wrapped.insert(wrapped.end(), compressed.begin(), compressed.end());
	CHECK(datagram_kind(wrapped.data(), wrapped.size()) == DatagramKind::Compressed);
	CHECK(decompress_datagram(wrapped.data(), wrapped.size()) == inner);
}

TEST(connectionless_packets_round_trip) {
	ConnectRequest connect;
	connect.server_challenge = 0x1234;
	connect.client_challenge = 0x5678;
	connect.name = "tfsourcetv";
	connect.version = "9876543";
	connect.auth = SteamAuth{76561197960265729ull, std::vector<std::uint8_t>(32, 0)};
	InfoReply info;
	info.protocol = 17;
	info.name = "test server";
	info.map = "cp_badlands";
	info.folder = "tf";
	info.game = "Team Fortress";
	info.app_id = 440;
	info.server_type = 'd';
	info.environment = 'l';
	info.version = "9876543";
	info.port = std::uint16_t{27015};
	info.sourcetv_port = std::uint16_t{27020};
	info.sourcetv_name = "SourceTV";
	ConnectChallenge challenge;
	challenge.server_challenge = 99;
	challenge.client_challenge = 0x5678;
	challenge.auth_protocol = AuthProtocol::Steam;
	challenge.server_steam_id = 90071992547409921ull;
	challenge.secure = true;

	const std::vector<ConnectionlessPacket> packets = {InfoRequest{}, InfoRequest{0xABCD}, InfoChallenge{0xABCD}, info,
		GetChallenge{0x5678}, challenge, connect, ConnectionAccepted{0x5678},
		ConnectionRejected{0x5678, "Bad password"}, OtherConnectionless{'l', {1, 2, 3}}};
	for (const ConnectionlessPacket &packet : packets) {
		const std::vector<std::uint8_t> bytes = write_connectionless(packet);
		CHECK(datagram_kind(bytes.data(), bytes.size()) == DatagramKind::Connectionless);
		const ConnectionlessPacket back = read_connectionless(bytes.data(), bytes.size());
		CHECK_EQUAL(back.index(), packet.index());
		CHECK(write_connectionless(back) == bytes);
	}
	const std::vector<std::uint8_t> connect_bytes = write_connectionless(connect);
	const auto back = std::get<ConnectRequest>(read_connectionless(connect_bytes.data(), connect_bytes.size()));
	CHECK(back.auth_protocol() == AuthProtocol::Steam);
	CHECK_EQUAL(std::get<SteamAuth>(back.auth).steam_id, 76561197960265729ull);
	CHECK_EQUAL(back.version, std::string("9876543"));
	const std::vector<std::uint8_t> info_bytes = write_connectionless(info);
	CHECK_EQUAL(
		std::get<InfoReply>(read_connectionless(info_bytes.data(), info_bytes.size())).sourcetv_name.value_or(""),
		std::string("SourceTV"));
}

TEST(client_messages_round_trip) {
	ClientInfoMessage info;
	info.server_count = 3;
	info.send_table_crc = 0xDEADBEEF;
	info.is_hltv = true;
	info.friends_name = "spectator";
	info.custom_files[2] = 0x1234;
	RespondCvarValueMessage cvar{-7, CvarQueryStatus::CvarNotFound, "cl_interp", ""};
	FileCrcCheckMessage crc_check;
	crc_check.path_id_code = 0;
	crc_check.path_id = "GAME";
	crc_check.prefix_code = 2;
	crc_check.file_name = "player.mdl";
	crc_check.file_length = 1000;
	FileMd5CheckMessage md5_check;
	md5_check.path_id_code = 1;
	md5_check.prefix_code = 0;
	md5_check.file_name = "maps/cp_badlands.bsp";
	md5_check.md5[0] = 0xAB;
	ListenEventsMessage events;
	events.event_bits[1] = 0x80000001u;

	const std::vector<ClientMessage> messages = {NopMessage{}, DisconnectMessage{"Disconnect by user."},
		NetTickMessage{1234, 0.015f, 0.001f}, StringCmdMessage{"say hello"},
		SetConVarMessage{{{"rate", "80000"}, {"cl_updaterate", "66"}}}, SignonStateMessage{SignonState::New, 3}, info,
		make_move_message({UserCommand{}}, 1), BaselineAckMessage{1234, 1}, events, cvar, crc_check,
		SaveReplayMessage{"replay", 3, 2.5f}, md5_check};
	for (const ClientMessage &message : messages) {
		BitWriter writer;
		write_client_message(writer, message, kNetworkProtocol);
		BitStream stream = writer.stream();
		const ClientMessageType type = read_client_message_type(stream);
		CHECK(type == client_message_type(message));
		const ClientMessage back = read_client_message(type, stream, kNetworkProtocol);
		CHECK_EQUAL(back.index(), message.index());
		BitWriter again;
		write_client_message(again, back, kNetworkProtocol);
		CHECK(again.bytes() == writer.bytes());
		CHECK_EQUAL(stream.bits_left(), 0u);
	}
}

TEST(user_commands_are_deltas) {
	UserCommand first;
	first.command_number = 10;
	first.tick_count = 500;
	first.view_angles = Vector{10.0f, 90.0f, 0.0f};
	first.forward_move = 450.0f;
	first.buttons = Button::Forward | Button::Attack;
	first.weapon_select = 123;
	first.weapon_subtype = std::uint8_t{5};
	first.mouse_dx = std::int16_t{-3};
	UserCommand second = first;
	second.command_number = 11;
	second.tick_count = 501;
	second.view_angles.y = 95.0f;
	const MoveMessage move = make_move_message({first, second}, 1);
	CHECK_EQUAL(move.new_commands, 1);
	CHECK_EQUAL(move.backup_commands, 1);
	const std::vector<UserCommand> back = read_move_commands(move);
	CHECK_EQUAL(back.size(), 2u);
	CHECK(back.size() == 2 && back[0] == first && back[1] == second);

	// Only what changed is sent: the numbers count up by one, one angle changed.
	BitWriter delta;
	write_user_command(delta, second, first);
	CHECK_EQUAL(delta.bit_count(), std::size_t(13 + 32));

	UserCommand too_far = first;
	too_far.weapon_select = 1 << 11;
	BitWriter refused;
	CHECK_THROWS(write_user_command(refused, too_far, UserCommand{}), ErrorKind::Unsupported);
	CHECK_EQUAL(refused.bit_count(), 0u);
	CHECK_THROWS(make_move_message(std::vector<UserCommand>(9), 1), ErrorKind::Unsupported);
}

TEST(send_table_crc_follows_send_table_compute_crc) {
	SendTable table{"DT_Test", true, {}};
	table.props.push_back(synthetic::prop(SendPropType::Int, "m_flSimulationTime", SendPropFlag::Unsigned, 8));
	table.props.push_back(synthetic::prop(SendPropType::Float, "m_flValue", SendPropFlag::NoScale, 32, -1.0f, 1.0f));
	SendPropDefinition exclude = synthetic::prop(SendPropType::Int, "m_flAnimTime", SendPropFlag::Exclude, 0);
	exclude.table_name = "DT_Other";
	table.props.push_back(exclude);
	SendPropDefinition element = synthetic::prop(SendPropType::Int, "000", SendPropFlag::InsideArray, 4);
	SendPropDefinition array = synthetic::prop(SendPropType::Array, "m_iArray");
	array.element_count = 3;
	array.array_element = std::make_shared<const SendPropDefinition>(element);
	table.props.push_back(array);
	ServerClass server_class;
	server_class.name = "CTest";
	server_class.table_name = "DT_Test";
	SendTableRegistry registry;
	registry.load({table}, {server_class});

	// The bytes SendTable_CRCTable feeds the CRC, written out by hand.
	std::vector<std::uint8_t> expected;
	const auto text = [&](const std::string &s) { expected.insert(expected.end(), s.begin(), s.end()); };
	const auto number = [&](std::uint32_t value) {
		for (int i = 0; i < 4; ++i) {
			expected.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
		}
	};
	const auto real = [&](float value) {
		std::uint32_t bits = 0;
		std::memcpy(&bits, &value, 4);
		number(bits);
	};
	text("DT_Test");
	number(5);
	number(0), text("m_flSimulationTime"), number(SendPropFlag::Unsigned | (1u << 16)), real(0), real(0), number(8);
	number(1), text("m_flValue"), number(SendPropFlag::NoScale), real(-1.0f), real(1.0f), number(32);
	number(0), text("m_flAnimTime"), number(SendPropFlag::Exclude), text("DT_Other");
	number(0), text("000"), number(SendPropFlag::InsideArray), real(0), real(0), number(4);
	number(5), text("m_iArray"), number(0), number(3);
	CHECK_EQUAL(send_table_crc(registry), detail::crc32(expected.data(), expected.size()));
	CHECK_THROWS(send_table_crc(SendTableRegistry{}), ErrorKind::State);
}

TEST(message_processor_builds_tables_from_messages_and_resets_on_a_level_change) {
	ClassInfoMessage classes;
	classes.class_count = 1;
	classes.entries.push_back({0, "CThing", "DT_Thing"});
	ServerInfoMessage server_info;
	server_info.protocol = 24;
	server_info.max_classes = 1;
	server_info.map_name = "cp_one";

	MessageProcessor processor(synthetic::header());
	DemoHandler handler;
	processor.process_message(handler, server_info);
	processor.process_message(handler, thing_send_table());
	processor.process_message(handler, classes);
	CHECK(processor.state().send_tables().find_class("CThing") != nullptr);
	processor.process_message(handler, synthetic::string_table_of("downloadables", 8, {}));
	CHECK(processor.state().string_tables().find("downloadables") != nullptr);

	// The next map's server info: the old map's tables go, the classes stay.
	server_info.map_name = "cp_two";
	processor.process_message(handler, server_info);
	CHECK(processor.state().string_tables().find("downloadables") == nullptr);
	CHECK(processor.state().send_tables().find_class("CThing") != nullptr);
	CHECK_EQUAL(processor.state().server_info().value_or(ServerInfoMessage{}).map_name, std::string("cp_two"));
}

TEST(datagrams_larger_than_the_engine_takes_are_refused) {
	// A split datagram beyond NET_MAX_MESSAGE.
	const std::vector<std::uint8_t> huge(300000, 0x11);
	const auto parts = split_datagram(huge, 5);
	SplitReassembler reassembler;
	for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
		CHECK(!reassembler.add(read_split_part(parts[i].data(), parts[i].size())));
	}
	CHECK_THROWS(reassembler.add(read_split_part(parts.back().data(), parts.back().size())), ErrorKind::Malformed);
	// A compressed datagram whose header tells more than NET_MAX_PAYLOAD is
	// refused before anything is decompressed.
	std::vector<std::uint8_t> wrapped = {0xFD, 0xFF, 0xFF, 0xFF, 'L', 'Z', 'S', 'S', 0x00, 0x00, 0x00, 0x10};
	CHECK_THROWS(decompress_datagram(wrapped.data(), wrapped.size()), ErrorKind::Malformed);
}

TEST(split_reassembler_refuses_hand_built_parts_it_cannot_hold) {
	const auto part_of = [](int split_size, std::size_t data_size) {
		SplitPart part;
		part.sequence = 1;
		part.number = 0;
		part.count = 2;
		part.split_size = split_size;
		part.data.assign(data_size, 0x22);
		return part;
	};
	SplitReassembler reassembler;
	CHECK_THROWS(reassembler.add(part_of(-1, 10)), ErrorKind::Malformed);
	CHECK_THROWS(reassembler.add(part_of(0x7FFFFFFF, 10)), ErrorKind::Malformed);
	CHECK_THROWS(reassembler.add(part_of(600, 601)), ErrorKind::Malformed);
}

TEST(netchan_packet_chunk_outside_its_transfer_is_refused) {
	const std::vector<std::uint8_t> data(kFragmentSize * 4);
	for (const auto &[start, count] : {std::pair<std::uint32_t, std::uint32_t>{0xFFFFFFFFu, 1},
			 std::pair<std::uint32_t, std::uint32_t>{0xFFFFFFFEu, 2}}) {
		OutgoingPacket packet = packet_of(1, 1);
		packet.subchannel = 0;
		packet.chunks[0] = chunk_of(data, start, count);
		CHECK_THROWS(write_netchan_packet(packet), ErrorKind::Unsupported);
	}
}

TEST(netchan_packet_on_a_subchannel_out_of_range_is_refused) {
	OutgoingPacket packet = packet_of(1, 1);
	packet.subchannel = kSubchannelCount;
	packet.chunks[0] = chunk_of(bytes_of("reliable"), 0, 1);
	CHECK_THROWS(write_netchan_packet(packet), ErrorKind::Unsupported);
}

TEST(netchan_fragments_out_of_order_join) {
	const std::vector<std::uint8_t> data = counting_bytes(kFragmentSize * 9 + 17);
	NetchanReceiver receiver(1);
	const auto send = [&](std::int32_t sequence, unsigned subchannel, std::uint32_t start, std::uint32_t count) {
		const std::vector<std::uint8_t> datagram = chunk_packet(sequence, subchannel, data, start, count);
		return received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	};
	CHECK(send(1, 0, 0, 3).transfers.empty());
	CHECK(send(2, 1, 7, 3).transfers.empty());
	const ReceivedPacket last = send(3, 2, 3, 4);
	CHECK_EQUAL(last.transfers.size(), 1u);
	if (!last.transfers.empty()) {
		CHECK(data_of(last.transfers[0].data) == data);
	}
}

TEST(netchan_receiver_is_unchanged_by_a_broken_packet) {
	const std::vector<std::uint8_t> data = counting_bytes(kFragmentSize * 5);
	NetchanReceiver receiver(1);
	const std::vector<std::uint8_t> first = chunk_packet(1, 0, data, 0, 2);
	received(receiver.receive(Bytes::copy(first.data(), first.size())));
	const std::vector<std::uint8_t> broken = forged::cut(chunk_packet(2, 1, data, 2, 3), 100);
	CHECK_THROWS(receiver.receive(Bytes::copy(broken.data(), broken.size())), ErrorKind::Truncated);
	CHECK_EQUAL(receiver.last_sequence(), 1);
	CHECK_EQUAL(int(receiver.reliable_state()), 0x01);
	CHECK_EQUAL(receiver.progress(TransferStream::Messages).value_or(std::make_pair(0, 0)).first,
		std::size_t(2 * kFragmentSize));
}

TEST(netchan_receiver_drops_a_packet_without_its_challenge) {
	NetchanReceiver receiver(42);
	CHECK(!drop_of(receiver, write_netchan_packet(packet_of(5, 42))));
	CHECK(drop_of(receiver, forged::without_challenge(write_netchan_packet(packet_of(6, 42)))) ==
		DropReason::MissingChallenge);
	CHECK_EQUAL(receiver.last_sequence(), 5);
}

TEST(netchan_receiver_drop_reason_changes_nothing) {
	NetchanReceiver receiver(42);
	const std::vector<std::uint8_t> datagram = write_netchan_packet(packet_of(5, 42));
	const Bytes bytes = Bytes::copy(datagram.data(), datagram.size());
	BitStream stream(bytes);
	const NetchanHeader header = read_netchan_header(stream);
	CHECK(!receiver.drop_reason(header, bytes));
	CHECK_EQUAL(receiver.last_sequence(), 0);
	received(receiver.receive(bytes));
	CHECK(receiver.drop_reason(header, bytes) == DropReason::Stale);
}

TEST(netchan_empty_chunk_drops_its_transfer) {
	const std::vector<std::uint8_t> data = counting_bytes(kFragmentSize * 4);
	NetchanReceiver receiver(1);
	const std::vector<std::uint8_t> first = chunk_packet(1, 1, data, 0, 1);
	received(receiver.receive(Bytes::copy(first.data(), first.size())));
	CHECK(receiver.progress(TransferStream::Messages).has_value());
	BitWriter empty_chunk;
	empty_chunk.write_bool(true);  // the messages stream has a chunk
	empty_chunk.write_bool(true);  // of fragments
	empty_chunk.write_bits(2, 18);  // from fragment 2
	empty_chunk.write_bits(0, 3);  // none of them
	empty_chunk.write_bool(false);  // the file stream has none
	const std::vector<std::uint8_t> second = forged::with_reliable_bits(2, 1, empty_chunk);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(second.data(), second.size())));
	CHECK(got.reliable_error.has_value());
	CHECK(!receiver.progress(TransferStream::Messages));
	CHECK_EQUAL(int(receiver.reliable_state()), 0x02);
}

TEST(netchan_transfer_that_does_not_decompress_is_dropped) {
	OutgoingPacket packet = packet_of(1, 1);
	packet.subchannel = 4;
	OutgoingChunk chunk = chunk_of(lzss_of_literals(bytes_of("abc")), 0, 1);
	chunk.uncompressed_size = 10;  // not the 3 bytes it holds
	packet.chunks[0] = chunk;
	packet.messages = messages_of({StringCmdMessage{"dropped with it"}});
	NetchanReceiver receiver(1);
	const std::vector<std::uint8_t> datagram = write_netchan_packet(packet);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(datagram.data(), datagram.size())));
	CHECK(got.reliable_error.has_value());
	CHECK(got.transfers.empty());
	CHECK_EQUAL(got.messages.bit_length(), 0u);
	CHECK(!receiver.progress(TransferStream::Messages));
	// Every fragment arrived: the data is confirmed, as the engine confirms it.
	CHECK_EQUAL(int(receiver.reliable_state()), 1 << 4);
}

TEST(netchan_more_fragments_than_the_transfer_has_drop_it) {
	const std::vector<std::uint8_t> data = counting_bytes(kFragmentSize * 4);
	NetchanReceiver receiver(1);
	const std::vector<std::uint8_t> first = chunk_packet(1, 0, data, 0, 3);
	received(receiver.receive(Bytes::copy(first.data(), first.size())));
	const std::vector<std::uint8_t> overlapping = chunk_packet(2, 1, data, 1, 3);
	const ReceivedPacket got = received(receiver.receive(Bytes::copy(overlapping.data(), overlapping.size())));
	CHECK(got.reliable_error.has_value());
	CHECK(got.transfers.empty());
	CHECK(!receiver.progress(TransferStream::Messages));
}

TEST(connectionless_reader_refuses_malformed_packets) {
	const std::vector<std::uint8_t> neither_challenge = {0xFF, 0xFF, 0xFF, 0xFF, 'A', 1, 2, 3, 4, 5, 6, 7, 8};
	CHECK_THROWS(read_connectionless(neither_challenge.data(), neither_challenge.size()), ErrorKind::Malformed);

	// The auth protocol of each: after the header, the kind and three numbers
	// of the challenge; after the header, the kind and the protocol of the connect.
	const auto with_auth_4 = [](std::vector<std::uint8_t> bytes, std::size_t at) {
		bytes[at] = 4;
		return bytes;
	};
	const std::vector<std::uint8_t> challenge = with_auth_4(write_connectionless(ConnectChallenge{}), 17);
	CHECK_THROWS(read_connectionless(challenge.data(), challenge.size()), ErrorKind::Malformed);
	ConnectRequest request;
	request.auth = std::string("cd key");
	const std::vector<std::uint8_t> connect = with_auth_4(write_connectionless(request), 9);
	CHECK_THROWS(read_connectionless(connect.data(), connect.size()), ErrorKind::Malformed);
}

TEST(split_datagram_refuses_what_parts_cannot_carry) {
	const std::vector<std::uint8_t> datagram(2000, 0x33);
	CHECK_THROWS(split_datagram(datagram, 1, kMinSplitSize + kSplitHeaderBytes - 1), ErrorKind::Unsupported);
	CHECK_THROWS(split_datagram(datagram, 1, kMaxRoutablePayload + 1), ErrorKind::Unsupported);
	CHECK_THROWS(split_datagram({}, 1), ErrorKind::Unsupported);
	// More than the 255 parts a part's count byte tells.
	const std::vector<std::uint8_t> too_large(255 * kMaxSplitSize + 1, 0x33);
	CHECK_THROWS(split_datagram(too_large, 1), ErrorKind::Unsupported);
}

TEST(message_processor_refuses_more_send_tables_than_the_engine_keeps) {
	MessageProcessor processor(synthetic::header());
	DemoHandler handler;
	for (std::size_t i = 0; i < 1024; ++i) {
		processor.process_message(handler, thing_send_table());
	}
	CHECK_THROWS(processor.process_message(handler, thing_send_table()), ErrorKind::Malformed);
}

TEST(message_processor_refuses_to_go_on_after_a_failure) {
	MessageProcessor processor(synthetic::header());
	DemoHandler handler;
	CHECK_THROWS(processor.process_message(handler, GameEventMessage{}), ErrorKind::State);
	try {
		processor.process_message(handler, NetTickMessage{7, 0.0f, 0.0f});
		CHECK(false);
	} catch (const ParseError &error) {
		CHECK(error.kind() == ErrorKind::State);
		CHECK_EQUAL(std::string(error.what()),
			std::string("the message processing failed before: game event before the game event list"));
	}
	CHECK_EQUAL(processor.state().server_tick(), 0);
}
