// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// Netchan packets that write_netchan_packet does not write, forged by the
// tests: without a challenge, with reliable data written bit by bit, or cut
// short. Each gets a valid checksum, so that a receiver reads it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "tfdemo/bitwriter.hpp"
#include "tfdemo/netchan.hpp"

namespace forged {

// The byte offsets of a netchan header's flags, checksum and challenge
// (with no choked count before it).
inline constexpr std::size_t kFlagsByte = 8;
inline constexpr std::size_t kChecksumByte = 9;
inline constexpr std::size_t kChallengeByte = 12;

// The datagram with its checksum set to its bytes.
inline std::vector<std::uint8_t> with_checksum(std::vector<std::uint8_t> datagram) {
	const std::uint16_t checksum = tfdemo::netchan_checksum(
		datagram.data() + tfdemo::kNetchanHeaderBytes, datagram.size() - tfdemo::kNetchanHeaderBytes);
	datagram[kChecksumByte] = static_cast<std::uint8_t>(checksum);
	datagram[kChecksumByte + 1] = static_cast<std::uint8_t>(checksum >> 8);
	return datagram;
}

// A packet of write_netchan_packet (without a choked count) with its
// challenge taken out. The pad bit count in the flags goes with the
// challenge bit it overlaps; the receiver needs neither.
inline std::vector<std::uint8_t> without_challenge(std::vector<std::uint8_t> datagram) {
	datagram[kFlagsByte] = static_cast<std::uint8_t>(datagram[kFlagsByte] & 0x1F);
	const auto challenge = datagram.begin() + static_cast<std::ptrdiff_t>(kChallengeByte);
	datagram.erase(challenge, challenge + 4);
	return with_checksum(std::move(datagram));
}

// A packet with reliable data on subchannel 0 as `reliable` writes it
// (each stream's bit and chunk), with the challenge and no messages.
inline std::vector<std::uint8_t> with_reliable_bits(
	std::int32_t sequence, std::uint32_t challenge, const tfdemo::BitWriter &reliable) {
	tfdemo::BitWriter out;
	out.write_i32(sequence);
	out.write_i32(0);  // ack
	out.write_u8(tfdemo::PacketFlag::Reliable | tfdemo::PacketFlag::Challenge);
	out.write_u16(0);  // the checksum, set below
	out.write_u8(0);  // reliable state
	out.write_u32(challenge);
	out.write_bits(0, 3);  // subchannel
	tfdemo::BitStream bits = reliable.stream();
	out.write_stream(bits);
	return with_checksum(out.take_bytes());
}

// The datagram cut to `size` bytes, its checksum set again.
inline std::vector<std::uint8_t> cut(std::vector<std::uint8_t> datagram, std::size_t size) {
	datagram.resize(size);
	return with_checksum(std::move(datagram));
}

}  // namespace forged
