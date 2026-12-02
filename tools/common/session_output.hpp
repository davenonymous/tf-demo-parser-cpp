// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The output of a session tool (tfsourcetv, tfplayer): one JSON line per report, or
// all reports in one JSON document, and the lines of libtfnet's events.
#pragma once

#include <iostream>
#include <sstream>

#include "json.hpp"
#include "tfnet/connection.hpp"

namespace tfdemo::cli {

// Writes reports to `stream` (stdout) as JSON lines, or collects them for
// one document. Every report is an object whose first member is its type; a
// tool writes its own report types the same way: begin(type), its members,
// end().
class Output {
public:
	explicit Output(bool document, std::ostream &stream = std::cout);

	// Starts a report of this type; its members follow, then end().
	JsonWriter &begin(const char *type);
	void end();

	// The last report: for a document, the document's end member.
	JsonWriter &begin_end();
	// Ends the last report and, for a document, prints the document.
	void finish();

private:
	bool document_;
	std::ostream &stream_;
	std::ostringstream buffer_;
	JsonWriter json_;
};

// The connection's statistics as an object.
void write_stats(JsonWriter &json, const tfnet::Stats &stats);
// The report of an event of the connection. Every event has one; a tool
// may report one otherwise, or not at all (SessionExtension::handle_event).
void write_event(Output &out, const tfnet::Event &event);

}  // namespace tfdemo::cli
