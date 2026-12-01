#!/usr/bin/env python3
# Copyright 2026 davenonymous
# SPDX-License-Identifier: MIT
#
# The end-to-end test of libtfnet and tfsourcetv against a running TF2
# server with SourceTV (tests/e2e/run.sh starts one in Docker). It drives the
# server over RCON and checks, each printed as PASS or FAIL:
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
#   - a player (tfnet_player_check) that joins, picks a class and walks.
#
# usage: e2e.py --tfsourcetv BIN --player-check BIN --address IP --demos DIR
#               [--game-port 27015] [--tv-port 27020] [--rcon-password PW]
#               [--schema DIR] [--long-seconds 90]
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
	"""A tfsourcetv run; its JSON lines once it ended."""

	def __init__(self, options, arguments, commands=(), stdin=False):
		self.command = [options.tfsourcetv, f"{options.address}:{options.tv_port}", "--tables", options.tables,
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


def check_player(options):
	result = subprocess.run([options.player_check, f"{options.address}:{options.game_port}", options.tables, "25"],
		capture_output=True, text=True, timeout=120)
	check("a player joins, picks a class and walks", result.returncode == 0,
		(result.stdout.strip() or result.stderr.strip())[:200])


def main():
	parser = argparse.ArgumentParser(description="End-to-end test of libtfnet and tfsourcetv")
	parser.add_argument("--tfsourcetv", required=True)
	parser.add_argument("--player-check", required=True)
	parser.add_argument("--address", required=True, help="the server's address, not 127.0.0.1")
	parser.add_argument("--demos", required=True, type=pathlib.Path, help="the server's tf/demos directory")
	parser.add_argument("--game-port", type=int, default=27015)
	parser.add_argument("--tv-port", type=int, default=27020)
	parser.add_argument("--rcon-password", default=os.environ.get("RCON_PASSWORD", "tfdemo-e2e"))
	parser.add_argument("--schema", type=pathlib.Path,
		default=pathlib.Path(__file__).resolve().parents[2] / "docs" / "schema")
	parser.add_argument("--long-seconds", type=int, default=90)
	options = parser.parse_args()

	rcon = wait_for_server(options, options.rcon_password, 180)
	# A match of bots, so that players move and events happen.
	rcon.run("tf_bot_quota 6; tf_bot_quota_mode normal; mp_waitingforplayers_cancel 1")
	# The signon's 140 KB at SourceTV's default rate (8000 bytes a second) take 18 s.
	rcon.run("tv_maxrate 0")
	tables = record_demo(rcon, options.demos)
	options.tables = str(tables)
	if not check("a demo recorded on the server gives the send tables", tables.is_file(), tables):
		sys.exit(1)

	validator = schema_validator(options.schema, "tfsourcetv")
	entities_validator = schema_validator(options.schema, "entities")
	if validator is None:
		print("e2e: jsonschema is not installed, the schema checks only parse the JSON", flush=True)
	scratch = options.demos
	check_spectator(options, validator, entities_validator, scratch)
	check_stdin(options, validator)
	check_document(options, validator)
	check_refused(options)
	check_player(options)
	check_long_session(options, options.long_seconds)
	check_level_change(options, rcon)
	failed = RESULTS.count(False)
	print(f"{len(RESULTS)} checks, {failed} failed", flush=True)
	sys.exit(1 if failed else 0)


if __name__ == "__main__":
	main()
