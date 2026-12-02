// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#include "session_output.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <variant>

#include "values.hpp"

namespace tfdemo::cli {

using namespace tfnet;

Output::Output(bool document, std::ostream &stream)
	: document_(document), stream_(stream), json_(document ? buffer_ : stream) {
	if (document_) {
		json_.begin_object();
		json_.key("reports").begin_array();
	}
}

JsonWriter &Output::begin(const char *type) {
	json_.begin_object();
	json_.key("type").value(type);
	return json_;
}

void Output::end() {
	json_.end_object();
	if (!document_) {
		json_.end_line();
		stream_.flush();
	}
}

JsonWriter &Output::begin_end() {
	if (document_) {
		json_.end_array();
		json_.key("end");
	}
	return begin("end");
}

void Output::finish() {
	end();
	if (document_) {
		json_.end_object();
		json_.end_line();
		stream_ << buffer_.str();
		stream_.flush();
	}
}

void write_stats(JsonWriter &json, const Stats &stats) {
	json.begin_object();
	json.key("packets_received").value(static_cast<std::int64_t>(stats.packets_received));
	json.key("bytes_received").value(static_cast<std::int64_t>(stats.bytes_received));
	json.key("packets_sent").value(static_cast<std::int64_t>(stats.packets_sent));
	json.key("bytes_sent").value(static_cast<std::int64_t>(stats.bytes_sent));
	json.key("packets_lost").value(static_cast<std::int64_t>(stats.packets_lost));
	json.key("packets_dropped").value(static_cast<std::int64_t>(stats.packets_dropped));
	json.key("reliable_transfers").value(static_cast<std::int64_t>(stats.reliable_transfers));
	json.key("entity_frames").value(static_cast<std::int64_t>(stats.entity_frames));
	json.key("level_changes").value(static_cast<std::int64_t>(stats.level_changes));
	json.key("seconds").value(static_cast<double>(stats.connected_for.count()) / 1000.0);
	json.end_object();
}

namespace {

// The report of each event. Every alternative of tfnet::Event has its own
// overload, so that a new one does not compile until it has a report.
struct EventWriter {
	Output &out;
	void operator()(const ServerInfoEvent &e) const {
		JsonWriter &json = out.begin("server_info");
		json.key("map").value(e.info.map_name);
		json.key("host_name").value(e.info.host_name);
		json.key("server_count").value(e.info.server_count);
		json.key("max_clients").value(static_cast<int>(e.info.max_clients));
		json.key("tick_interval").value(e.info.tick_interval);
		json.key("os").value(std::string(1, e.info.os));
		out.end();
	}
	void operator()(const InGameEvent &e) const {
		out.begin("in_game").key("tick").value(e.tick);
		out.end();
	}
	void operator()(const LevelChangeEvent &) const {
		out.begin("level_change");
		out.end();
	}
	void operator()(const DisconnectedEvent &e) const {
		JsonWriter &json = out.begin("disconnected");
		json.key("cause").value(to_string(e.cause));
		json.key("reason").value(e.reason);
		out.end();
	}
	void operator()(const EntityFrameEvent &e) const {
		JsonWriter &json = out.begin("frame");
		json.key("tick").value(e.tick);
		json.key("entities").begin_object();
		for (const EntityReport &entity : e.entities) {
			json.key(std::to_string(entity.index));
			if (!entity.present) {
				json.null();
				continue;
			}
			json.begin_object();
			json.key("class").value(entity.class_name);
			json.key("serial").value(entity.serial);
			json.key("props").begin_object();
			for (const PropReport &prop : entity.props) {
				json.key(prop.name);
				write_prop_value(json, prop.value);
			}
			json.end_object();
			if (const auto tick = entity.simulation_tick; tick.has_value()) {
				json.key("simulation_tick").value(*tick);
			}
			json.end_object();
		}
		json.end_object();
		out.end();
	}
	void operator()(const GameEventReport &e) const {
		JsonWriter &json = out.begin("event");
		json.key("tick").value(e.tick);
		json.key("name").value(e.name);
		json.key("values");
		write_game_event_values(json, e.values);
		out.end();
	}
	void operator()(const UserMessageEvent &e) const {
		JsonWriter &json = out.begin("user_message");
		json.key("tick").value(e.tick);
		write_user_message_members(json, e.message);
		out.end();
	}
	void operator()(const ChatEvent &e) const {
		JsonWriter &json = out.begin("chat");
		json.key("tick").value(e.tick);
		json.key("kind").value(chat_kind_name(e.line.kind));
		json.key("token").value(e.line.token);
		json.key("client").value(e.line.client);
		json.key("sender").value(e.line.sender);
		json.key("text").value(e.line.text);
		out.end();
	}
	void operator()(const MenuEvent &e) const {
		JsonWriter &json = out.begin("menu");
		json.key("tick").value(e.tick);
		json.key("text").value(e.text);
		json.key("keys").begin_array();
		for (int key = 1; key <= 10; ++key) {
			if (e.keys & (1u << (key - 1))) {
				json.value(key % 10);
			}
		}
		json.end_array();
		json.key("display_seconds").value(e.display_seconds);
		json.key("items").begin_array();
		for (const MenuItem &item : e.items) {
			json.begin_object();
			json.key("key").value(item.key);
			json.key("text").value(item.text);
			json.key("selectable").value(item.selectable);
			json.end_object();
		}
		json.end_array();
		out.end();
	}
	void operator()(const ConVarsEvent &e) const {
		JsonWriter &json = out.begin("convars");
		json.key("tick").value(e.tick);
		json.key("convars").begin_object();
		for (const auto &convar : e.convars) {
			json.key(convar.name).value(convar.value);
		}
		json.end_object();
		out.end();
	}
	void operator()(const PrintEvent &e) const {
		JsonWriter &json = out.begin("print");
		json.key("tick").value(e.tick);
		json.key("text").value(e.text);
		out.end();
	}
	void operator()(const StatsEvent &e) const {
		JsonWriter &json = out.begin("stats");
		json.key("stats");
		write_stats(json, e.stats);
		out.end();
	}
	void operator()(const CvarQueryEvent &e) const {
		JsonWriter &json = out.begin("cvar_query");
		json.key("tick").value(e.tick);
		json.key("name").value(e.name);
		json.key("cookie").value(e.cookie);
		if (const auto *value = std::get_if<std::string>(&e.answer)) {
			json.key("answer").value("value");
			json.key("value").value(*value);
		} else {
			json.key("answer").value(to_string(std::get<CvarStatus>(e.answer)));
			json.key("value").null();
		}
		out.end();
	}
};

}  // namespace

void write_event(Output &out, const Event &event) { std::visit(EventWriter{out}, event); }

}  // namespace tfdemo::cli
