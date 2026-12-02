// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The JSON of the values the tools print, so that tfdemo, tfsourcetv and
// tfplayer print a property, an event or a user message the same way.
#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

#include "json.hpp"
#include "tfdemo/gameevent.hpp"
#include "tfdemo/parser.hpp"
#include "tfdemo/usermessage.hpp"

namespace tfdemo::cli {

// The kind of a chat line as the tools print it: "chat", "plain" or "notice".
const char *chat_kind_name(ChatLine::Kind kind) noexcept;
void write_vector(JsonWriter &json, const Vector &v);
// null for a property never sent, a number, an array of two or three
// floats for vectors, a string, or an array of such values.
void write_prop_value(JsonWriter &json, const PropValue &value);
void write_game_event_value(JsonWriter &json, const GameEventValue &value);
// The game event's values as an object, by key.
void write_game_event_values(JsonWriter &json, const std::vector<std::pair<std::string, GameEventValue>> &values);
// The members of a user message after its tick: type, name and, by its
// kind, its decoded fields or its raw data in hex.
void write_user_message_members(JsonWriter &json, const UserMessage &message);
// The object of `tfdemo entities` (docs/schema/entities.schema.json): the
// entities of the state, all or of these classes, at these ticks.
void write_entities_document(
	JsonWriter &json, const ParserState &state, DemoTick tick, const std::set<std::string> &classes);

}  // namespace tfdemo::cli
