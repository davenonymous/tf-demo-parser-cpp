// Copyright 2026 davenonymous
// SPDX-License-Identifier: MIT
//
// Uses libtfnet without a server: the properties a connection reports by
// default, and a simulation tick decoded as the client decodes it.
#include <cstdio>

#include "tfnet/connection.hpp"

int main() {
	const auto props = tfnet::default_entity_props();
	std::printf("tfnet: %zu default properties, simulation tick %d\n", props.size(),
		static_cast<int>(tfnet::simulation_tick(100, 1000, 1)));
	return props.empty() ? 1 : 0;
}
