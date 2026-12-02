#!/usr/bin/env python3
# Copyright 2026 davenonymous
# SPDX-License-Identifier: MIT
#
# The end-to-end test of libtfnet, tfsourcetv and tfplayer against a running
# TF2 server with SourceTV on sv_lan 1, and one on sv_lan 0 (tests/e2e/run.sh
# starts both in Docker). It drives the server over RCON and checks, each
# printed as PASS or FAIL:
#
#   - a demo recorded on the server gives the send tables;
#   - a spectator session: the signon, frames with the selected entities,
#     game events, the answer to a console command, a dump in the schema of
#     `tfdemo entities`, statistics without lost packets, every line in the
#     schema of tfsourcetv, the end and its exit code;
#   - commands on stdin (a subscription, a command, a line that is no
#     command, quit) and the end of stdin;
#   - a level change during a session, which the spectator follows on the
#     same connection;
#   - a long session that keeps receiving;
#   - one JSON document with --document;
#   - a connection to a port nothing answers on;
#   - a player (tfplayer) that joins red as a soldier, walks while it holds
#     forward (its own entity, in frames) and jumps;
#   - SourceMod's admin menu, chosen from with menu:, for an admin by name
#     and password (admins_simple.ini), also without --menus (menu lines
#     only while subscribed), and none for another player;
#   - cvar answers given as options and commands (the server has nothing
#     that queries a cvar: SourceMod and TF2 only do so for plugins);
#   - a silence longer than the server's sv_timeout, which drops the player;
#   - a level change, after which the player joins its team and class again;
#   - a server on sv_lan 0, which the player refuses to join;
#   - every line of tfplayer in its schema.
#
# usage: e2e.py --tfsourcetv BIN --tfplayer BIN --address IP --demos DIR
#               [--game-port 27015] [--tv-port 27020] [--lan0-port 27115]
#               [--rcon-password PW] [--admin-password PW] [--schema DIR]
#               [--long-seconds 90]
# The address is the machine's own (a server ignores 127.0.0.1); the demos
# directory is the server's tf/demos. Exits 1 when a check failed.
import argparse
import json
import os
import pathlib
import socket
import struct
import subprocess
import sys
import threading
import time

RESULTS = []
# The client cvar that carries a SourceMod admin's password (its PassInfoVar).
PASS_INFO_VAR = "_e2e_password"


def check(name, passed, detail=""):
	RESULTS.append(bool(passed))
	print(f"{'PASS' if passed else 'FAIL'}  {name}{': ' + str(detail) if detail else ''}", flush=True)
	return bool(passed)


class Rcon:
	"""The Source RCON protocol over TCP."""

	def __init__(self, host, port, password):
		self.socket = socket.create_connection((host, port), timeout=15)
		self.next_id = 1
		self.send(3, password)
		while True:
			packet_id, kind, _ = self.receive()
			if kind == 2:
				if packet_id == -1:
					raise RuntimeError("RCON password refused")
				return

	def send(self, kind, body):
		packet_id = self.next_id
		self.next_id += 1
		payload = struct.pack("<ii", packet_id, kind) + body.encode() + b"\0\0"
		self.socket.sendall(struct.pack("<i", len(payload)) + payload)
		return packet_id

	def receive(self):
		size = struct.unpack("<i", self.read(4))[0]
		data = self.read(size)
		packet_id, kind = struct.unpack("<ii", data[:8])
		return packet_id, kind, data[8:-2].decode(errors="replace")

	def read(self, count):
		data = b""
		while len(data) < count:
			chunk = self.socket.recv(count - len(data))
			if not chunk:
				raise RuntimeError("RCON connection closed")
			data += chunk
		return data

	def run(self, command):
		command_id = self.send(2, command)
		marker = self.send(2, "")
		output = ""
		while True:
			packet_id, _, body = self.receive()
			if packet_id == marker:
				return output
			if packet_id == command_id:
				output += body


class Session:
	"""A tfsourcetv run (a tfplayer run with player=True); its JSON lines once
	it ended."""

	def __init__(self, options, arguments, commands=(), stdin=False, player=False, port=None):
		tool, default_port = (options.tfplayer, options.game_port) if player else (options.tfsourcetv, options.tv_port)
		self.command = [tool, f"{options.address}:{port or default_port}", "--tables", options.tables,
			*arguments, *commands]
		self.process = subprocess.Popen(self.command, stdin=subprocess.PIPE if stdin else subprocess.DEVNULL,
			stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
		self.lines = []
		self.reader = threading.Thread(target=self.read, daemon=True)
		self.reader.start()

	def read(self):
		for line in self.process.stdout:
			self.lines.append(line)

	def reports(self, kind=None):
		parsed = [json.loads(line) for line in list(self.lines) if line.strip()]
		return [report for report in parsed if kind is None or report.get("type") == kind]

	def wait_for(self, kind, seconds):
		deadline = time.time() + seconds
		while time.time() < deadline:
			if self.reports(kind):
				return True
			if self.process.poll() is not None:
				self.reader.join(5)
				return bool(self.reports(kind))
			time.sleep(0.1)
		return False

	def write(self, line):
		self.process.stdin.write(line + "\n")
		self.process.stdin.flush()

	def finish(self, seconds=120):
		try:
			self.process.wait(seconds)
		except subprocess.TimeoutExpired:
			self.process.kill()
			self.process.wait()
		self.reader.join(5)
		self.stderr = self.process.stderr.read()
		return self.process.returncode


def schema_validator(schema_dir, name):
	try:
		from jsonschema import Draft202012Validator
	except ImportError:
		return None
	schema = json.loads((schema_dir / f"{name}.schema.json").read_text())
	Draft202012Validator.check_schema(schema)
	return Draft202012Validator(schema)


def invalid_lines(validator, reports):
	if validator is None:
		return []
	return [f"{report.get('type')}: {error.message}" for report in reports for error in validator.iter_errors(report)]


def record_demo(rcon, demos):
	rcon.run("tv_stoprecord")
	rcon.run("tv_record demos/e2e")
	time.sleep(4)
	rcon.run("tv_stoprecord")
	path = demos / "e2e.dem"
	deadline = time.time() + 10
	while time.time() < deadline and not (path.is_file() and path.stat().st_size > 0):
		time.sleep(0.5)
	return path


def check_spectator(options, validator, entities_validator, scratch):
	dump = scratch / "e2e-dump.json"
	session = Session(options,
		["--seconds", "25", "--entity", "CTFPlayer", "--entity", "0", "--prop", "m_iHealth", "--prop", "m_vecOrigin",
			"--events", "--prints", "--stats", "5"],
		["raw:status", "wait:1000", f"dump:{dump}"])
	code = session.finish()
	reports = session.reports()
	kinds = [report["type"] for report in reports]
	check("the spectator connects and asks the version", "connected" in kinds and reports[0].get("version"),
		reports[0] if reports else session.stderr.strip())
	check("the signon brings the server info, then the game", "server_info" in kinds and "in_game" in kinds)
	frames = session.reports("frame")
	players = [entity for frame in frames for index, entity in frame["entities"].items()
		if entity and entity["class"] == "CTFPlayer"]
	check("frames report the selected entities with their properties", len(frames) > 100 and players and
		all("m_iHealth" in player["props"] and "simulation_tick" in player for player in players),
		f"{len(frames)} frames, {len(players)} player entries")
	check("the world, selected by index, is in every frame", frames and all(frame["entities"].get("0") for frame in frames))
	check("game events arrive", session.reports("event"), f"{len(session.reports('event'))} events")
	prints = "".join(report["text"] for report in session.reports("print"))
	check("a console command is answered", "map" in prints.lower(), prints[:120].replace("\n", " "))
	dumped = json.loads(dump.read_text()) if dump.is_file() else {}
	check("a dump has the entities, as tfdemo entities prints them",
		len(dumped.get("entities", [])) > 100 and not invalid_lines(entities_validator, [dumped]),
		f"{len(dumped.get('entities', []))} entities")
	end = reports[-1] if reports else {}
	stats = end.get("stats", {})
	check("the session ends after --seconds with exit code 0", code == 0 and end.get("reason") == "seconds",
		f"exit {code}, {end.get('reason')}")
	check("no packet is lost or dropped", stats and stats["packets_lost"] == 0 and stats["packets_dropped"] == 0, stats)
	check("statistics come every --stats seconds", len(session.reports("stats")) >= 4)
	invalid = invalid_lines(validator, reports)
	check("every line follows the tfsourcetv schema", not invalid, invalid[:3])


def check_stdin(options, validator):
	session = Session(options, ["--stdin", "--seconds", "60"], stdin=True)
	in_game = session.wait_for("in_game", 60)
	session.write("subscribe:prints")
	session.write("no command")
	session.write("raw:status")
	session.write("wait:2000")
	session.write("quit")
	code = session.finish()
	commands = [report["command"] for report in session.reports("command")]
	check("commands on stdin run in order once in game",
		in_game and commands == ["subscribe:prints", "raw:status", "wait:2000"], commands)
	check("a line that is no command is reported", session.reports("error"))
	check("an answer arrives after subscribing", session.reports("print"))
	end = session.reports("end")
	check("quit ends the session with exit code 3", code == 3 and end and end[0]["reason"] == "quit", f"exit {code}")

	closed = Session(options, ["--stdin"], stdin=True)
	closed.wait_for("in_game", 60)
	closed.process.stdin.close()
	code = closed.finish(30)
	check("the end of stdin ends the session with exit code 4", code == 4, f"exit {code}")
	check("the stdin sessions follow the schema", not invalid_lines(validator, session.reports() + closed.reports()))


def check_level_change(options, rcon):
	session = Session(options, ["--seconds", "90", "--entity", "0", "--stats", "10"])
	in_game = session.wait_for("in_game", 60)
	rcon_answer = ""
	try:
		rcon_answer = rcon.run("changelevel cp_badlands")
	except (OSError, RuntimeError) as error:
		rcon_answer = str(error)
	followed = False
	deadline = time.time() + 75
	while time.time() < deadline and session.process.poll() is None:
		kinds = [report["type"] for report in session.reports()]
		if "level_change" in kinds and kinds.count("in_game") >= 2:
			after = kinds.index("level_change")
			followed = "frame" in kinds[after:]
			if followed:
				break
		time.sleep(0.5)
	session.process.terminate()
	code = session.finish(30)
	kinds = [report["type"] for report in session.reports()]
	check("a level change is followed on the same connection",
		in_game and followed and kinds.count("connected") == 1 and kinds.count("server_info") >= 2,
		f"{kinds.count('server_info')} server infos, {kinds.count('in_game')} in game, {rcon_answer.strip()[:60]}")
	check("SIGTERM ends the session with exit code 130", code == 130, f"exit {code}")


def wait_for_server(options, password, seconds):
	deadline = time.time() + seconds
	while time.time() < deadline:
		try:
			rcon = Rcon(options.address, options.game_port, password)
			if "map" in rcon.run("status"):
				return rcon
		except (OSError, RuntimeError):
			pass
		time.sleep(2)
	raise RuntimeError("the server did not come up")


def check_long_session(options, seconds):
	session = Session(options, ["--seconds", str(seconds), "--stats", "10"])
	code = session.finish(seconds + 90)
	samples = [report["stats"] for report in session.reports("stats")]
	# From the first frame on: the signon comes before.
	samples = [sample for sample in samples if sample["entity_frames"] > 0]
	growing = all(later["packets_received"] > earlier["packets_received"] and
		later["entity_frames"] > earlier["entity_frames"] for earlier, later in zip(samples, samples[1:]))
	end = session.reports("end")
	stats = end[0].get("stats", {}) if end else {}
	check(f"a session of {seconds} s keeps receiving frames", code == 0 and len(samples) >= seconds // 10 - 2 and growing,
		f"exit {code}, {len(samples)} samples")
	check(f"nothing is lost in {seconds} s", stats and stats["packets_lost"] == 0 and stats["packets_dropped"] == 0, stats)


def check_document(options, validator):
	result = subprocess.run([options.tfsourcetv, f"{options.address}:{options.tv_port}", "--tables", options.tables,
		"--document", "--seconds", "15", "--events"], capture_output=True, text=True, timeout=120)
	lines = [line for line in result.stdout.splitlines() if line.strip()]
	document = json.loads(lines[0]) if len(lines) == 1 else {}
	check("--document prints one JSON document at the end",
		result.returncode == 0 and document.get("end", {}).get("reason") == "seconds" and
		not invalid_lines(validator, [document]), f"{len(lines)} lines, exit {result.returncode}")


def check_refused(options):
	result = subprocess.run([options.tfsourcetv, f"{options.address}:1", "--tables", options.tables, "--seconds", "5"],
		capture_output=True, text=True, timeout=60)
	lines = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
	check("a port nothing answers on fails with exit code 1",
		result.returncode == 1 and lines and lines[-1]["type"] == "end" and lines[-1]["reason"] == "error",
		f"exit {result.returncode}: {result.stderr.strip()}")


# The position of the player's own entity: x and y in the local exclusive
# table, z apart.
LOCAL_ORIGIN = "DT_TFLocalPlayerExclusive.m_vecOrigin"


def own_entities(session):
	"""(tick, the player's own entity) of each frame of a session with
	--entity self as the only entity."""
	return [(frame["tick"], entity) for frame in session.reports("frame")
		for entity in frame["entities"].values() if entity]


def reports_tick(session, kind):
	"""The tick of the first report of this kind, None without one."""
	reports = session.reports(kind)
	return reports[0]["tick"] if reports else None


def commands_after_in_game(session, number):
	"""The commands reported after the number-th in_game (from 1), up to the
	next level change."""
	commands, in_game = [], 0
	for report in session.reports():
		if report["type"] == "in_game":
			in_game += 1
		elif report["type"] == "level_change" and in_game == number:
			break
		elif report["type"] == "command" and in_game == number:
			commands.append(report["command"])
	return commands


def check_player_walks(options, validator):
	session = Session(options,
		["--seconds", "30", "--team", "red", "--class", "soldier", "--entity", "self", "--prop", LOCAL_ORIGIN,
			"--prop", "m_iTeamNum"],
		["wait:6000", "buttons:forward", "look:0:0", "wait:2000", "look:0:90", "wait:2000", "look:0:180", "wait:2000",
			"look:0:270", "wait:2000", "hold:jump:500", "release", "wait:1000", "quit"], player=True)
	code = session.finish()
	reports = session.reports()
	commands = commands_after_in_game(session, 1)
	check("tfplayer joins red as a soldier once in game",
		commands[:2] == ["raw:jointeam red", "raw:joinclass soldier"], commands[:3])
	controls = session.reports("controls")
	check("held buttons are reported as controls lines",
		controls and controls[0]["buttons"] == ["forward"] and controls[0]["button_bits"] == 8 and
		any(control["buttons"] == ["jump", "forward"] for control in controls) and controls[-1]["buttons"] == [],
		[control["buttons"] for control in controls])
	entities = own_entities(session)
	on_red = [entity for _, entity in entities if entity["props"].get("m_iTeamNum") == 2]
	check("its own entity (--entity self) is on red", on_red, f"{len(entities)} frames, {len(on_red)} on red")
	# Its spawn: where it stands on red before it walks (wait:6000 after in_game).
	in_game_tick = reports_tick(session, "in_game")
	standing = [entity["props"].get(LOCAL_ORIGIN) for tick, entity in entities
		if entity["props"].get("m_iTeamNum") == 2 and in_game_tick is not None and tick < in_game_tick + 5 * 66]
	spawn = standing[-1] if standing and isinstance(standing[-1], list) else None
	origins = [entity["props"].get(LOCAL_ORIGIN) for tick, entity in entities
		if entity["props"].get("m_iTeamNum") == 2 and in_game_tick is not None and tick >= in_game_tick + 5 * 66]
	origins = [origin for origin in origins if isinstance(origin, list)]
	moved = max((((x - spawn[0]) ** 2 + (y - spawn[1]) ** 2) ** 0.5 for x, y in origins), default=0) if spawn else 0
	check("it walks while it holds forward", moved > 100, f"{moved:.0f} units from its spawn")
	end = reports[-1] if reports else {}
	check("quit ends the player's session with exit code 3", code == 3 and end.get("reason") == "quit",
		f"exit {code}: {session.stderr.strip()}")
	invalid = invalid_lines(validator, reports)
	check("every line follows the tfplayer schema", not invalid, invalid[:3])


def check_admin_menu(options, validator):
	admin = Session(options,
		["--seconds", "25", "--name", "tfplayer-admin", "--user-info", f"{PASS_INFO_VAR}={options.admin_password}",
			"--menus", "--cvar-queries", "--cvar", "cl_language=german", "--cvar", "sv_cheats:protected"],
		["menu:Server Commands", "raw:sm_admin", "wait:3000", "menu:No such item", "menu:Server Commands",
			"wait:3000", "cvar:cl_language:unanswered", "quit"], player=True)
	code = admin.finish()
	menus = admin.reports("menu")
	errors = [report["message"] for report in admin.reports("error")]
	first = menus[0] if menus else {}
	check("an admin by name and password gets SourceMod's admin menu, with its items",
		first.get("text", "").startswith("Admin Menu") and
		{"key": 2, "text": "Server Commands", "selectable": True} in first.get("items", []),
		[item["text"] for item in first.get("items", [])])
	check("menu: chooses an item of the last menu",
		"menu:Server Commands" in commands_after_in_game(admin, 1) and
		any(menu["text"].startswith("Server Commands") for menu in menus),
		sorted({menu["text"].splitlines()[0] for menu in menus}))
	check("menu: without a menu, or without a matching item, is an error line",
		len(errors) == 2 and "no menu" in errors[0] and "No such item" in errors[1], errors)
	check("cvar answers are taken as options and commands",
		code == 3 and "cvar:cl_language:unanswered" in commands_after_in_game(admin, 1),
		f"exit {code}, {len(admin.reports('cvar_query'))} queries")

	unseen = Session(options,
		["--seconds", "40", "--name", "tfplayer-admin", "--user-info", f"{PASS_INFO_VAR}={options.admin_password}"],
		["raw:sm_admin", "wait:3000", "menu:Server Commands", "wait:1000", "subscribe:menus", "wait:6000",
			"unsubscribe:menus", "wait:6000", "quit"], player=True)
	unseen.finish()
	kinds = [(report["type"], report.get("command")) for report in unseen.reports()]
	subscribed = kinds.index(("command", "subscribe:menus")) if ("command", "subscribe:menus") in kinds else 0
	unsubscribed = kinds.index(("command", "unsubscribe:menus")) if ("command", "unsubscribe:menus") in kinds else 0
	menus = [index for index, (kind, _) in enumerate(kinds) if kind == "menu"]
	resent = [unseen.reports()[index]["text"].splitlines()[0] for index in menus]
	check("menu: chooses without --menus, and menus are printed only while subscribed",
		subscribed and unsubscribed and ("command", "menu:Server Commands") in kinds[:subscribed] and
		not unseen.reports("error") and menus and all(subscribed < index < unsubscribed for index in menus) and
		all(text.startswith("Server Commands") for text in resent), resent)

	user = Session(options, ["--seconds", "10", "--name", "tfplayer-user", "--menus", "--prints"],
		["raw:sm_admin", "wait:3000", "quit"], player=True)
	user.finish()
	prints = "".join(report["text"] for report in user.reports("print"))
	check("a player without the password gets no admin menu",
		user.reports("in_game") and not user.reports("menu") and "access" in prints, prints.strip().splitlines()[-1:])
	invalid = invalid_lines(validator, admin.reports() + unseen.reports() + user.reports())
	check("the menu sessions follow the tfplayer schema", not invalid, invalid[:3])


def check_silence(options, rcon):
	timeout = rcon.run("sv_timeout").split('"')
	previous = timeout[3] if len(timeout) > 3 else "65"
	rcon.run("sv_timeout 5")
	try:
		session = Session(options, ["--seconds", "60"], ["wait:2000", "silence:20000"], player=True)
		code = session.finish()
	finally:
		rcon.run(f"sv_timeout {previous}")
	disconnected = session.reports("disconnected")
	check("a silence longer than sv_timeout makes the server drop the player",
		code == 5 and disconnected and disconnected[0]["cause"] == "server",
		f"exit {code}, {disconnected[0]['reason'] if disconnected else 'not disconnected'}")


def check_player_level_change(options, rcon, validator):
	session = Session(options, ["--stdin", "--seconds", "150", "--team", "red", "--class", "heavy", "--entity", "self",
		"--prop", "m_iTeamNum"], stdin=True, player=True)
	in_game = session.wait_for("in_game", 60)
	time.sleep(3)
	rcon.run("changelevel cp_badlands")
	back = False
	deadline = time.time() + 100
	while time.time() < deadline and session.process.poll() is None:
		if len(session.reports("in_game")) >= 2 and own_entities(session) and \
				own_entities(session)[-1][0] > session.reports("in_game")[1]["tick"] + 300:
			back = True
			break
		time.sleep(0.5)
	session.write("quit")
	code = session.finish(30)
	again = commands_after_in_game(session, 2)
	check("after a level change the player joins its team and class again",
		in_game and back and again[:2] == ["raw:jointeam red", "raw:joinclass heavyweapons"], again[:2])
	second = session.reports("in_game")[1]["tick"] if len(session.reports("in_game")) > 1 else None
	team = [entity["props"].get("m_iTeamNum") for tick, entity in own_entities(session) if second and tick > second]
	check("its own entity is on red after the level change", team and team[-1] == 2,
		f"m_iTeamNum {team[-1] if team else None}, exit {code}")
	check("the level change session follows the tfplayer schema", not invalid_lines(validator, session.reports()))


def a2s_info(address, port):
	"""The server's A2S_INFO answer, b"" without one."""
	query = b"\xff\xff\xff\xffTSource Engine Query\x00"
	with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
		udp.settimeout(2)
		try:
			udp.sendto(query, (address, port))
			answer = udp.recv(1400)
			if answer[4:5] == b"A":
				udp.sendto(query + answer[5:9], (address, port))
				answer = udp.recv(1400)
		except OSError:
			return b""
	return answer if answer[4:5] == b"I" else b""


def vac_secured(answer):
	"""The VAC byte of an A2S_INFO answer: whether the server is secure."""
	at = 6
	for _ in range(4):  # name, map, folder, game
		at = answer.index(b"\0", at) + 1
	return answer[at + 2 + 6] == 1  # after the app ID: players, max, bots, type, environment, visibility


def check_lan_refused(options, validator):
	deadline = time.time() + 240
	secure = False
	while time.time() < deadline and not secure:
		answer = a2s_info(options.address, options.lan0_port)
		secure = bool(answer) and vac_secured(answer)
		if not secure:
			time.sleep(2)
	if not check("the sv_lan 0 server logs on to Steam and says it is secure", secure):
		return
	session = Session(options, ["--seconds", "10"], player=True, port=options.lan0_port)
	code = session.finish()
	end = session.reports("end")
	message = end[0].get("message", "") if end else ""
	check("the player refuses a server on sv_lan 0 with exit code 1",
		code == 1 and end[0]["reason"] == "error" and "secure server" in message and not session.reports("connected"),
		f"exit {code}: {message}")
	check("the refusal follows the tfplayer schema", not invalid_lines(validator, session.reports()))


def main():
	parser = argparse.ArgumentParser(description="End-to-end test of libtfnet, tfsourcetv and tfplayer")
	parser.add_argument("--tfsourcetv", required=True)
	parser.add_argument("--tfplayer", required=True)
	parser.add_argument("--address", required=True, help="the server's address, not 127.0.0.1")
	parser.add_argument("--demos", required=True, type=pathlib.Path, help="the server's tf/demos directory")
	parser.add_argument("--game-port", type=int, default=27015)
	parser.add_argument("--tv-port", type=int, default=27020)
	parser.add_argument("--lan0-port", type=int, default=27115, help="the game port of the server on sv_lan 0")
	parser.add_argument("--rcon-password", default=os.environ.get("RCON_PASSWORD", "tfdemo-e2e"))
	parser.add_argument("--admin-password", default="tfdemo-e2e-admin",
		help="the password of tfplayer-admin in the server's admins_simple.ini")
	parser.add_argument("--schema", type=pathlib.Path,
		default=pathlib.Path(__file__).resolve().parents[2] / "docs" / "schema")
	parser.add_argument("--long-seconds", type=int, default=90)
	options = parser.parse_args()

	rcon = wait_for_server(options, options.rcon_password, 180)
	# A match of bots, so that players move and events happen.
	rcon.run("tf_bot_quota 6; tf_bot_quota_mode normal; mp_waitingforplayers_cancel 1")
	# The signon's 140 KB at SourceTV's default rate (8000 bytes a second) take 18 s.
	rcon.run("tv_maxrate 0")
	# SourceMod ignores its default PassInfoVar, _password: admin passwords need another.
	rcon.run(f"sm config PassInfoVar {PASS_INFO_VAR}")
	tables = record_demo(rcon, options.demos)
	options.tables = str(tables)
	if not check("a demo recorded on the server gives the send tables", tables.is_file(), tables):
		sys.exit(1)

	validator = schema_validator(options.schema, "tfsourcetv")
	player_validator = schema_validator(options.schema, "tfplayer")
	entities_validator = schema_validator(options.schema, "entities")
	if validator is None:
		print("e2e: jsonschema is not installed, the schema checks only parse the JSON", flush=True)
	scratch = options.demos
	check_spectator(options, validator, entities_validator, scratch)
	check_stdin(options, validator)
	check_document(options, validator)
	check_refused(options)
	check_player_walks(options, player_validator)
	check_admin_menu(options, player_validator)
	check_silence(options, rcon)
	check_lan_refused(options, player_validator)
	check_long_session(options, options.long_seconds)
	check_level_change(options, rcon)
	check_player_level_change(options, rcon, player_validator)
	failed = RESULTS.count(False)
	print(f"{len(RESULTS)} checks, {failed} failed", flush=True)
	sys.exit(1 if failed else 0)


if __name__ == "__main__":
	main()
