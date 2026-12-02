// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// The made-up server of fake_server.hpp for the C API test, which is C: it
// accepts one connection, a spectator's or a player's, so that the test has
// a tfnet_connection.
#include <cstddef>
#include <cstring>
#include <string>

#include "fake_server.hpp"

extern "C" {

// Starts a server answering the handshake, of players when `player` (with
// a challenge that says secure when `secure`), of spectators otherwise, and
// writes its "host:port" into `address`; NULL when it cannot start or the
// address does not fit.
void *fake_server_start(char *address, std::size_t size, int player, int secure) {
	try {
		auto *server = new fake::Server(player ? tfdemo::AuthProtocol::Steam : tfdemo::AuthProtocol::HashedCdKey,
			secure != 0 ? fake::Security::Secure : fake::Security::NotSecure);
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

// The password of the connect the client sent.
const char *fake_server_password(void *server) {
	return static_cast<fake::Server *>(server)->connect_request().password.c_str();
}

// Ends the handshake without waiting for a connect.
void fake_server_stop(void *server) { static_cast<fake::Server *>(server)->stop(); }

void fake_server_free(void *server) { delete static_cast<fake::Server *>(server); }

}  // extern "C"
