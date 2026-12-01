/* Copyright 2026 davenonymous
 * SPDX-License-Identifier: MIT
 *
 * The C API of libtfnet: live connections to Team Fortress 2 servers, as a
 * SourceTV spectator or as a player. It is part of the C library libtfdemo
 * when that is built with TFDEMO_BUILD_NET, and follows the conventions of
 * tfdemo.h (statuses, tfdemo_last_error, out pointers cleared first, NULL
 * handles not allowed). A connection's state is read with tfdemo.h's
 * functions through the view tfnet_state() gives.
 *
 * A connection is driven by tfnet_poll(): it receives, answers the server,
 * sends what is due and returns the number of events since the last poll,
 * read with tfnet_event_* by index until the next poll. Nothing is reported
 * unless subscribed to (tfnet_subscribe_*); the state is kept either way.
 */
#ifndef TFNET_H
#define TFNET_H

#include <stddef.h>
#include <stdint.h>

#include "tfdemo.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tfnet_options tfnet_options;
typedef struct tfnet_connection tfnet_connection;

typedef enum tfnet_kind {
	TFNET_SPECTATOR = 0, /* SourceTV's port (tv_port) */
	TFNET_PLAYER = 1 /* the game port; only a server on sv_lan 1 accepts it */
} tfnet_kind;

typedef enum tfnet_phase {
	TFNET_SIGNON = 0, /* connected, receiving the server's state */
	TFNET_IN_GAME = 1, /* the signon is complete; frames arrive */
	TFNET_DISCONNECTED = 2 /* for good */
} tfnet_phase;

/* ---------------------------------------------------------------- options */

/* Options for a connection to `address` ("host:port"; a host name's IPv4
 * addresses are tried first); NULL when out of memory or without an
 * address. A server ignores packets from 127.0.0.1: use the machine's own
 * address. */
TFDEMO_API tfnet_options *tfnet_options_new(tfnet_kind kind, const char *address);
TFDEMO_API void tfnet_options_free(tfnet_options *options);
/* The server's send tables, from a demo of the same server build (one it
 * recorded with tv_record); required. Read when set. */
TFDEMO_API tfdemo_status tfnet_options_set_tables(tfnet_options *options, const char *demo_path);
TFDEMO_API tfdemo_status tfnet_options_set_name(tfnet_options *options, const char *name);
/* The game version to connect with; asked of the server when not set. */
TFDEMO_API tfdemo_status tfnet_options_set_version(tfnet_options *options, const char *version);
/* Players only: the SteamID64 the server sees. */
TFDEMO_API tfdemo_status tfnet_options_set_steam_id(tfnet_options *options, uint64_t steam_id);
/* A client cvar sent to the server and answered to its queries
 * (cl_updaterate, cl_interp, ...); cl_cmdrate sets how often packets go
 * out. */
TFDEMO_API tfdemo_status tfnet_options_set_user_info(tfnet_options *options, const char *name, const char *value);
/* How long the handshake may take and how long the server may stay silent,
 * in milliseconds (defaults 10000 and 30000), each above 0 and at most 24
 * hours. During a signon the server may stay silent for 300 seconds at
 * least, as the game's client allows. */
TFDEMO_API tfdemo_status tfnet_options_set_timeouts(
	tfnet_options *options, int32_t connect_milliseconds, int32_t silence_milliseconds);
/* What the state decodes (entities, temp entities, sounds; the summary
 * field is ignored). */
TFDEMO_API tfdemo_status tfnet_options_set_parse(tfnet_options *options, const tfdemo_options *parse);

/* ------------------------------------------------------------- connection */

/* Connects, waiting for the handshake: TFDEMO_ERROR_REJECTED with the
 * server's reason, TFDEMO_ERROR_TIMEOUT without an answer,
 * TFDEMO_ERROR_NETWORK when the address does not resolve,
 * TFDEMO_ERROR_ARGUMENT for options that cannot work (no tables, a
 * spectator on a game port). */
TFDEMO_API tfdemo_status tfnet_connect(const tfnet_options *options, tfnet_connection **out);
/* Disconnects (when still connected) and frees the connection. */
TFDEMO_API void tfnet_free(tfnet_connection *connection);

/* Waits up to `timeout_milliseconds` for the server, handles what it sends,
 * sends what is due and sets the number of events; returns early once
 * events are ready. After TFNET_DISCONNECTED was reported,
 * TFDEMO_ERROR_STATE. */
TFDEMO_API tfdemo_status tfnet_poll(tfnet_connection *connection, int32_t timeout_milliseconds, size_t *event_count);

TFDEMO_API tfnet_phase tfnet_get_phase(const tfnet_connection *connection);
/* The game version connected with; valid while the connection lives. */
TFDEMO_API const char *tfnet_get_version(const tfnet_connection *connection);
/* The state the server's messages built, for tfdemo.h's state functions
 * (tfdemo_get_entity, tfdemo_class_*, tfdemo_string_table_*,
 * tfdemo_player_by_*, tfdemo_get_server_info, tfdemo_read_game_state,
 * tfdemo_state_copy, ...); valid while the connection lives, its contents
 * until the next poll. tfdemo_step and tfdemo_run refuse it. */
TFDEMO_API const tfdemo_parser *tfnet_state(const tfnet_connection *connection);

/* A console command run on the server as this client's ("say hi",
 * "status"), sent reliably with the next packet. */
TFDEMO_API tfdemo_status tfnet_send_command(tfnet_connection *connection, const char *command);

/* What a player does from its next user command on. */
typedef struct tfnet_controls {
	uint32_t buttons; /* IN_* bits: 1 attack, 2 jump, 4 duck, 8 forward, 16 back, 512 left, 1024 right, ... */
	float view_angles[3]; /* pitch, yaw, roll in degrees */
	int has_movement; /* 0: forward and side movement follow the movement buttons */
	float movement[3]; /* forward, side, up when has_movement */
	uint8_t impulse; /* sent once */
	int32_t weapon_select; /* an entity index, sent once; 0 for none */
} tfnet_controls;

/* TFDEMO_ERROR_STATE for a spectator. */
TFDEMO_API tfdemo_status tfnet_set_controls(tfnet_connection *connection, const tfnet_controls *controls);
/* Ends the connection with a reason the server gets; the next poll reports
 * it (TFNET_EVENT_DISCONNECTED, cause TFNET_CAUSE_LOCAL). */
TFDEMO_API tfdemo_status tfnet_disconnect(tfnet_connection *connection, const char *reason);

/* ---------------------------------------------------------- subscriptions */

/* Every frame reports these entities (TFNET_EVENT_ENTITY_FRAME): by index,
 * or every entity of a class. on 0 ends a subscription. */
TFDEMO_API tfdemo_status tfnet_subscribe_entity_index(tfnet_connection *connection, int32_t index, int on);
TFDEMO_API tfdemo_status tfnet_subscribe_entity_class(tfnet_connection *connection, const char *class_name, int on);
/* The properties reported, by name or "table.name"; m_vecOrigin,
 * m_angRotation and m_flSimulationTime while none is subscribed. */
TFDEMO_API tfdemo_status tfnet_subscribe_prop(tfnet_connection *connection, const char *name, int on);
/* Every game event (TFNET_EVENT_GAME_EVENT), or those of a name. A name
 * subscribed while all events are changes nothing; ending one name's
 * subscription then is TFDEMO_ERROR_ARGUMENT: end all of them and subscribe
 * the wanted ones. */
TFDEMO_API tfdemo_status tfnet_subscribe_events(tfnet_connection *connection, int on);
TFDEMO_API tfdemo_status tfnet_subscribe_event(tfnet_connection *connection, const char *name, int on);

typedef enum tfnet_source {
	TFNET_SOURCE_USER_MESSAGES = 0, /* TFNET_EVENT_USER_MESSAGE */
	TFNET_SOURCE_CHAT = 1, /* TFNET_EVENT_CHAT */
	TFNET_SOURCE_MENUS = 2, /* TFNET_EVENT_MENU */
	TFNET_SOURCE_CONVARS = 3, /* TFNET_EVENT_CONVARS */
	TFNET_SOURCE_PRINTS = 4 /* TFNET_EVENT_PRINT */
} tfnet_source;

TFDEMO_API tfdemo_status tfnet_subscribe(tfnet_connection *connection, tfnet_source source, int on);
/* TFNET_EVENT_STATS every `interval_milliseconds`, at most 24 hours; 0
 * ends it. */
TFDEMO_API tfdemo_status tfnet_subscribe_stats(tfnet_connection *connection, int32_t interval_milliseconds);

/* ----------------------------------------------------------------- events */

typedef enum tfnet_event_type {
	TFNET_EVENT_SERVER_INFO = 0, /* a signon started: tfdemo_get_server_info(tfnet_state()) has the map */
	TFNET_EVENT_IN_GAME = 1, /* the signon is complete */
	TFNET_EVENT_LEVEL_CHANGE = 2, /* the server changes the level; the signon runs again (no data, tick 0) */
	TFNET_EVENT_DISCONNECTED = 3,
	TFNET_EVENT_ENTITY_FRAME = 4,
	TFNET_EVENT_GAME_EVENT = 5,
	TFNET_EVENT_USER_MESSAGE = 6,
	TFNET_EVENT_CHAT = 7,
	TFNET_EVENT_MENU = 8,
	TFNET_EVENT_CONVARS = 9,
	TFNET_EVENT_PRINT = 10,
	TFNET_EVENT_STATS = 11
} tfnet_event_type;

/* The events of the last poll, valid until the next poll; an index out of
 * range gives -1 or TFDEMO_ERROR_ARGUMENT, an event of another type
 * TFDEMO_ERROR_STATE. */
TFDEMO_API int32_t tfnet_event_type_of(const tfnet_connection *connection, size_t event);
/* The server tick of an event; 0 for those that have none. */
TFDEMO_API int32_t tfnet_event_tick(const tfnet_connection *connection, size_t event);

typedef enum tfnet_disconnect_cause {
	TFNET_CAUSE_SERVER = 0, /* the server disconnected the client, with its reason */
	TFNET_CAUSE_TIMEOUT = 1, /* the server went silent */
	TFNET_CAUSE_ERROR = 2, /* the server sent what cannot be read */
	TFNET_CAUSE_LOCAL = 3 /* tfnet_disconnect */
} tfnet_disconnect_cause;

TFDEMO_API tfdemo_status tfnet_event_disconnected(
	const tfnet_connection *connection, size_t event, tfnet_disconnect_cause *cause, const char **reason);

/* An entity of a frame. */
typedef struct tfnet_frame_entity {
	int32_t index;
	int present; /* 0: selected by index, but not there or out of the PVS */
	const char *class_name; /* "" when not present */
	int32_t serial;
	size_t prop_count; /* the subscribed properties its class has */
	int has_simulation_tick;
	int32_t simulation_tick; /* the server tick of its m_flSimulationTime */
} tfnet_frame_entity;

TFDEMO_API size_t tfnet_frame_entity_count(const tfnet_connection *connection, size_t event);
TFDEMO_API tfdemo_status tfnet_frame_entity_at(
	const tfnet_connection *connection, size_t event, size_t entity, tfnet_frame_entity *out);
/* A property of an entity of a frame, with its name as subscribed. */
TFDEMO_API tfdemo_status tfnet_frame_entity_prop(const tfnet_connection *connection, size_t event, size_t entity,
	size_t prop, const char **name, tfdemo_prop_value *out);

typedef enum tfnet_value_type {
	TFNET_VALUE_STRING = 1,
	TFNET_VALUE_FLOAT = 2,
	TFNET_VALUE_INT = 3, /* long, short and byte keys */
	TFNET_VALUE_BOOL = 4
} tfnet_value_type;

typedef struct tfnet_value {
	tfnet_value_type type;
	const char *string_value;
	float float_value;
	int32_t int_value; /* also 0 or 1 for a bool */
} tfnet_value;

TFDEMO_API const char *tfnet_game_event_name(const tfnet_connection *connection, size_t event);
TFDEMO_API size_t tfnet_game_event_key_count(const tfnet_connection *connection, size_t event);
TFDEMO_API tfdemo_status tfnet_game_event_key(
	const tfnet_connection *connection, size_t event, size_t key, const char **name, tfnet_value *out);

/* The user message, for tfdemo.h's tfdemo_user_message_* functions; NULL
 * for another event. */
TFDEMO_API const tfdemo_user_message *tfnet_user_message(const tfnet_connection *connection, size_t event);
TFDEMO_API tfdemo_status tfnet_chat(const tfnet_connection *connection, size_t event, tfdemo_chat *out);

typedef struct tfnet_menu {
	const char *text;
	uint16_t keys; /* bit 0 for key 1 up to bit 9 for key 0 */
	int32_t display_seconds; /* -1 until chosen or replaced */
} tfnet_menu;

TFDEMO_API tfdemo_status tfnet_menu_of(const tfnet_connection *connection, size_t event, tfnet_menu *out);

TFDEMO_API size_t tfnet_convar_count(const tfnet_connection *connection, size_t event);
TFDEMO_API tfdemo_status tfnet_convar(
	const tfnet_connection *connection, size_t event, size_t convar, const char **name, const char **value);

TFDEMO_API const char *tfnet_print_text(const tfnet_connection *connection, size_t event);

typedef struct tfnet_stats {
	uint64_t packets_received;
	uint64_t bytes_received;
	uint64_t packets_sent;
	uint64_t bytes_sent;
	uint64_t packets_lost; /* never arrived */
	uint64_t packets_dropped; /* arrived and refused */
	uint64_t reliable_transfers;
	uint64_t entity_frames;
	uint64_t level_changes;
	int64_t connected_milliseconds;
} tfnet_stats;

/* The statistics a TFNET_EVENT_STATS reported. */
TFDEMO_API tfdemo_status tfnet_event_stats(const tfnet_connection *connection, size_t event, tfnet_stats *out);
/* The statistics now. */
TFDEMO_API tfnet_stats tfnet_get_stats(const tfnet_connection *connection);

/* The server tick of a property encoded against the tick count
 * (m_flSimulationTime, m_flAnimTime) at server tick `tick` for the entity
 * at `entity_index`, as the client decodes it. */
TFDEMO_API int32_t tfnet_simulation_tick(int64_t value, int32_t tick, int32_t entity_index);

#ifdef __cplusplus
}
#endif

#endif
