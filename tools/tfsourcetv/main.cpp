// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// tfsourcetv: watches a server's SourceTV as a spectator and prints what it
// is sent, as JSON lines (or one JSON document), for tests and scripts.
#include "tool.hpp"

int main(int argc, char **argv) {
	tfdemo::cli::SessionExtension shared_only;
	return tfdemo::cli::run_tool(tfdemo::cli::sourcetv_tool(), shared_only, argc, argv);
}
