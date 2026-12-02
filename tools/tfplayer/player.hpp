// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// tfplayer's part of the session: its options (password, SteamID, cvar
// answers, team and class), its commands (buttons, looking, moving, weapons,
// menus, cvar answers, silence) and its controls line.
#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "session.hpp"

namespace tfdemo::cli {

// A value of an option or a command that tfplayer refuses; its message says
// why.
class BadValue : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

// The tfdemo::Button bits of names joined with '+' ("forward+jump"),
// tfdemo::Button's names in lower case. A BadValue for an unknown name or
// none.
std::uint32_t buttons_of(const std::string &text);
// The names of the bits in `buttons`, in the order of their bits.
std::vector<std::string> button_names_of(std::uint32_t buttons);
// "NAME=VALUE" or "NAME:STATUS" (not_found, not_valid, protected,
// unanswered), whichever of '=' and ':' comes first. A BadValue for anything
// else.
std::pair<std::string, tfnet::CvarAnswer> cvar_answer_of(const std::string &text);
// An individual account's SteamID64 in decimal: universe 1 to 4, account
// type 1 (individual), an account number above 0. A BadValue otherwise.
std::uint64_t steam_id_of(const std::string &text);

// What tfplayer's commands act on while the session runs: the controls it
// holds and the last menu it received, whether or not menus are reported.
// Every change of the held controls goes to the connection and is reported
// as a controls line.
class PlayerState {
public:
	void hold_buttons(SessionContext &context, std::uint32_t buttons);
	void look(SessionContext &context, float pitch, float yaw);
	// std::nullopt: the movement follows the movement buttons again.
	void move(SessionContext &context, std::optional<tfdemo::Vector> movement);
	// Holds `buttons` on top of the held ones until `duration` passed
	// (end_hold_when_due); the next command runs after that.
	void hold_for(SessionContext &context, std::uint32_t buttons, std::chrono::milliseconds duration);
	// Sends the weapon select with the next user command, once. The
	// connection keeps it pending until a user command carried it, also
	// through the controls changes after it, which select no weapon.
	void select_weapon(SessionContext &context, int weapon_index);
	// Once per round of the session: releases the buttons of a hold that
	// ended.
	void on_poll(SessionContext &context);

	void remember_menu(const tfnet::MenuEvent &menu) { menu_ = menu; }
	// Whether menus are reported (--menus, subscribe:menus); they are
	// received and remembered for menu: either way.
	void report_menus(bool on) noexcept { report_menus_ = on; }
	bool menus_reported() const noexcept { return report_menus_; }
	void forget_menu() noexcept { menu_.reset(); }
	// Sends "menuselect N" for the first selectable item of the last menu
	// whose text contains `text` (case-sensitive), and forgets the menu. A
	// CommandError for no menu or no such item.
	void choose_menu_item(SessionContext &context, const std::string &text);

private:
	// What the controls line reports.
	struct Held {
		std::uint32_t buttons = 0;
		float pitch = 0.0f;
		float yaw = 0.0f;
		std::optional<tfdemo::Vector> movement;

		bool operator==(const Held &other) const {
			return buttons == other.buttons && pitch == other.pitch && yaw == other.yaw && movement == other.movement;
		}
		bool operator!=(const Held &other) const { return !(*this == other); }
	};
	struct Hold {
		std::uint32_t buttons = 0;
		std::chrono::steady_clock::time_point until;
	};

	Held held_now() const;
	// The connection's controls of `held`: no impulse, no weapon select.
	static tfnet::Controls controls_of(const Held &held);
	// Hands the held controls to the connection, selecting no weapon (which
	// keeps a pending select), and reports them when they changed.
	void apply(SessionContext &context);

	std::uint32_t buttons_ = 0;
	float pitch_ = 0.0f;
	float yaw_ = 0.0f;
	std::optional<tfdemo::Vector> movement_;
	std::optional<Hold> hold_;
	// What the connection holds before the first change.
	Held reported_;
	std::optional<tfnet::MenuEvent> menu_;
	bool report_menus_ = false;
};

// tfplayer's options and commands on top of the shared session.
class PlayerExtension : public SessionExtension {
public:
	explicit PlayerExtension(PlayerState &state) : state_(state) {}

	bool take_option(OptionCursor &options) override;
	void check_arguments() override;
	// tfplayer's commands, and subscribe:menus and unsubscribe:menus, which
	// turn the menu lines on and off.
	std::optional<ParsedCommand> parse_command(const std::string &text) const override;
	void configure(tfnet::ConnectOptions &options) const override;
	// Subscribes the connection to menus for good: menu: chooses from the
	// last menu, reported or not.
	void on_connected(SessionContext &context) override;
	// Leaves a menu unreported while menus are not reported.
	bool handle_event(SessionContext &context, const tfnet::Event &event) override;
	void on_event(SessionContext &context, const tfnet::Event &event) override;
	void on_poll(SessionContext &context) override;

private:
	// Sends --team and --class, each reported as a command line.
	void join(SessionContext &context) const;

	PlayerState &state_;
	std::string password_;
	std::optional<std::uint64_t> steam_id_;
	std::map<std::string, tfnet::CvarAnswer> cvar_answers_;
	std::optional<std::string> team_;
	// The class as joinclass takes it ("heavyweapons" for heavy).
	std::optional<std::string> class_;
};

}  // namespace tfdemo::cli
