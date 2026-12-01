// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The made-up server of fake_server.hpp for the C API test, which is C: it
// accepts one connection, so that the test has a tfnet_connection.
#include <cstddef>
#include <cstring>
#include <string>

#include "fake_server.hpp"

extern "C" {

// Starts a server answering the handshake and writes its "host:port" into
// `address`; NULL when it cannot start or the address does not fit.
void *fake_server_start(char *address, std::size_t size) {
	try {
		auto *server = new fake::Server();
		const std::string text = server->address();
		if (text.size() >= size) {
			delete server;
			return nullptr;
		}
		std::memcpy(address, text.c_str(), text.size() + 1);
		server->accept();
		return server;
	} catch (...) {
		return nullptr;
	}
}

// Waits for the handshake; 1 when the client connected.
int fake_server_join(void *server) { return static_cast<fake::Server *>(server)->join() ? 1 : 0; }

void fake_server_free(void *server) { delete static_cast<fake::Server *>(server); }

}  // extern "C"
