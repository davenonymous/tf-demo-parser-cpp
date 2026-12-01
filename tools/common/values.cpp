// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
#include "values.hpp"

namespace tfdemo::cli {

const char *chat_kind_name(ChatLine::Kind kind) noexcept {
	switch (kind) {
	case ChatLine::Kind::Chat: return "chat";
	case ChatLine::Kind::Plain: return "plain";
	case ChatLine::Kind::Notice: return "notice";
	}
	return "chat";
}

void write_vector(JsonWriter &json, const Vector &v) {
	json.begin_array().value(v.x).value(v.y).value(v.z).end_array();
}

void write_prop_value(JsonWriter &json, const PropValue &value) {
	struct Writer {
		JsonWriter &json;
		void operator()(std::monostate) const { json.null(); }
		void operator()(std::int64_t v) const { json.value(v); }
		void operator()(float v) const { json.value(v); }
		void operator()(const Vector &v) const { write_vector(json, v); }
		void operator()(const VectorXY &v) const { json.begin_array().value(v.x).value(v.y).end_array(); }
		void operator()(const std::string &v) const { json.value(v); }
		void operator()(const PropArray &v) const {
			json.begin_array();
			for (const auto &element : v) {
				std::visit(*this, element.value);
			}
			json.end_array();
		}
	};
	std::visit(Writer{json}, value.value);
}

void write_game_event_value(JsonWriter &json, const GameEventValue &value) {
	std::visit([&json](const auto &v) { json.value(v); }, value);
}

void write_game_event_values(JsonWriter &json, const std::vector<std::pair<std::string, GameEventValue>> &values) {
	json.begin_object();
	for (const auto &[key, value] : values) {
		json.key(key);
		write_game_event_value(json, value);
	}
	json.end_object();
}

void write_user_message_members(JsonWriter &json, const UserMessage &message) {
	json.key("type").value(message.type);
	json.key("name").value(message.name);
	if (const auto *say = std::get_if<SayText2>(&message.body)) {
		json.key("client").value(say->client);
		json.key("chat").value(say->is_chat);
		json.key("message").value(say->message);
		json.key("params").begin_array();
		for (const auto &param : say->params) {
			json.value(param);
		}
		json.end_array();
	} else if (const auto *text = std::get_if<TextMsg>(&message.body)) {
		json.key("destination").value(static_cast<int>(text->destination));
		json.key("message").value(text->message);
		json.key("params").begin_array();
		for (const auto &param : text->params) {
			json.value(param);
		}
		json.end_array();
	} else if (std::holds_alternative<RawUserMessage>(message.body)) {
		json.key("bits").value(static_cast<std::int64_t>(message.data.bit_length()));
		std::string hex;
		static constexpr char kDigits[] = "0123456789abcdef";
		for (const auto byte : message.data.to_bytes()) {
			hex.push_back(kDigits[byte >> 4]);
			hex.push_back(kDigits[byte & 15]);
		}
		json.key("data").value(hex);
	} else {
		json.key("decoded").value(true);
	}
}

void write_entities_document(
	JsonWriter &json, const ParserState &state, DemoTick tick, const std::set<std::string> &classes) {
	json.begin_object();
	json.key("tick").value(tick);
	json.key("server_tick").value(state.server_tick());
	json.key("entities").begin_array();
	for (const Entity *entity : state.entities()) {
		if (!classes.empty() && classes.count(entity->server_class->name) == 0) {
			continue;
		}
		json.begin_object();
		json.key("index").value(entity->index);
		json.key("serial").value(entity->serial);
		json.key("class").value(entity->server_class->name);
		json.key("in_pvs").value(entity->in_pvs);
		// [index, "table.name", value]: names repeat within a class (array
		// element tables), indices do not.
		json.key("props").begin_array();
		for (std::size_t i = 0; i < entity->props.size(); ++i) {
			if (!entity->props[i].is_set()) {
				continue;
			}
			const FlatProp &prop = entity->server_class->props[i];
			json.begin_array().value(static_cast<std::int64_t>(i)).value(prop.table_name + "." + prop.name);
			write_prop_value(json, entity->props[i]);
			json.end_array();
		}
		json.end_array();
		json.end_object();
	}
	json.end_array();
	json.end_object();
}

}  // namespace tfdemo::cli
