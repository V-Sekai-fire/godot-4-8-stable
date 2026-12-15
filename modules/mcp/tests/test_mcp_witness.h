/**************************************************************************/
/*  test_mcp_witness.h                                                    */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

// Property tests of the MCP transport with witness-cpp. Each model is written from
// the behaviour the GDScript addon documented (a 256-slot FIFO buffer, a budget of
// 16 per poll, 503 when full, ports 8788 and 8789), not from the constants in the
// headers, and each property has a falsifiability twin that must find a case.

#include "../mcp_command_buffer.h"
#include "../mcp_runtime.h"
#include "../mcp_server.h"

#include "core/io/json.h"
#include "core/os/os.h"
#include "tests/test_macros.h"

#include <thirdparty/witness-cpp/include/witness/ladder.h>

#include <cctype>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace TestMCPWitness {

// --- Command buffer against a deque model ---------------------------------

struct BufferOp {
	bool record = true;
	int value = 0;
	int budget = 0;
};

struct BufferScript {
	int capacity = 1;
	std::vector<BufferOp> ops;
};

static BufferScript gen_buffer_script(::witness::RNG &rng, const ::witness::Level &lvl) {
	BufferScript s;
	s.capacity = rng.int_range(1, 8);
	const int n = rng.int_range(0, MAX(1, lvl.fin_bound / 8));
	// Some scripts mostly record, so the ring fills and refuses; others mostly drain.
	const int record_weight = rng.int_range(1, 9);
	for (int i = 0; i < n; i++) {
		BufferOp op;
		op.record = rng.int_range(0, 9) < record_weight;
		op.value = i;
		op.budget = rng.int_range(-2, 10);
		s.ops.push_back(op);
	}
	return s;
}

// Runs the script on the buffer and on the model; returns false at the first
// disagreement in an answer or in the observable state after an operation.
static bool buffer_agrees_with_model(const BufferScript &p_script, int p_submit_cap = -1) {
	MCPCommandBuffer<int> buffer(p_script.capacity);
	std::deque<int> model;
	uint64_t refused = 0;
	for (const BufferOp &op : p_script.ops) {
		if (op.record) {
			const bool model_ok = (int)model.size() < p_script.capacity;
			if (model_ok) {
				model.push_back(op.value);
			} else {
				refused++;
			}
			if (buffer.record(op.value) != model_ok) {
				return false;
			}
		} else {
			const int take = MIN(MAX(op.budget, 0), (int)model.size());
			const LocalVector<int> got = buffer.submit(op.budget);
			if ((int)got.size() != take || (p_submit_cap >= 0 && (int)got.size() > p_submit_cap)) {
				return false;
			}
			for (int i = 0; i < take; i++) {
				if (got[i] != model.front()) {
					return false;
				}
				model.pop_front();
			}
		}
		if ((int)buffer.pending() != (int)model.size() || buffer.get_dropped() != refused ||
				buffer.is_full() != ((int)model.size() == p_script.capacity) || buffer.is_empty() != model.empty() ||
				(int)buffer.capacity() != p_script.capacity) {
			return false;
		}
	}
	return true;
}

TEST_CASE("[MCP][Witness] the command buffer is a bounded FIFO that counts refusals") {
	::witness::Generator<BufferScript> gen = &gen_buffer_script;
	std::function<bool(const BufferScript &)> pred = [](const BufferScript &s) { return buffer_agrees_with_model(s); };
	const ::witness::Trial t = ::witness::resolve<BufferScript>("buffer == deque model", gen, pred);
	INFO(t.message);
	CHECK(t.outcome != ::witness::Outcome::FOUND);

	SUBCASE("falsifiability: the generator does fill the ring and get refusals") {
		std::function<bool(const BufferScript &)> never_refuses = [](const BufferScript &s) {
			MCPCommandBuffer<int> buffer(s.capacity);
			for (const BufferOp &op : s.ops) {
				if (op.record) {
					buffer.record(op.value);
				} else {
					buffer.submit(op.budget);
				}
			}
			return buffer.get_dropped() == 0;
		};
		const ::witness::Trial f = ::witness::resolve<BufferScript>("never refuses", gen, never_refuses);
		CHECK(f.outcome == ::witness::Outcome::FOUND);
	}

	SUBCASE("falsifiability: a submit larger than 3 is reached, so the budget is exercised") {
		std::function<bool(const BufferScript &)> capped = [](const BufferScript &s) { return buffer_agrees_with_model(s, 3); };
		const ::witness::Trial f = ::witness::resolve<BufferScript>("submits at most 3", gen, capped);
		CHECK(f.outcome == ::witness::Outcome::FOUND);
	}
}

TEST_CASE("[MCP] the server's buffer and budget are the documented 256 and 16") {
	CHECK(MCPServer::BUFFER_CAPACITY == 256);
	CHECK(MCPServer::SUBMIT_PER_POLL == 16);
	CHECK(MCPServer::DEFAULT_PORT == 8788);
	CHECK(MCPRuntime::DEFAULT_PORT == 8789);
}

// --- HTTP request parsing, delivered in pieces ------------------------------

struct WireRequest {
	std::string method;
	std::string path;
	std::vector<std::pair<std::string, std::string>> headers;
	std::string body; // UTF-8, possibly multibyte.
	int cut = 0; // How many bytes of the wire form have arrived.
};

static std::string wire_bytes(const WireRequest &p_request) {
	std::string out = p_request.method + " " + p_request.path + " HTTP/1.1\r\n";
	for (const std::pair<std::string, std::string> &h : p_request.headers) {
		out += h.first + ": " + h.second + "\r\n";
	}
	out += "Content-Length: " + std::to_string(p_request.body.size()) + "\r\n\r\n";
	out += p_request.body;
	return out;
}

static WireRequest gen_wire_request(::witness::RNG &rng, const ::witness::Level &lvl) {
	static const char *methods[] = { "POST", "GET", "OPTIONS", "DELETE", "PUT" };
	static const char *pieces[] = { "a", "Z", "{", "}", "\"", ":", " ", "0", "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\xa6\x8a", "\\n" };
	WireRequest r;
	r.method = methods[rng.int_range(0, 4)];
	r.path = rng.int_range(0, 3) == 0 ? "/other" : "/mcp";
	const int header_count = rng.int_range(0, 3);
	for (int i = 0; i < header_count; i++) {
		r.headers.push_back({ "X-H" + std::to_string(i), "v" + std::to_string(rng.int_range(0, 99)) });
	}
	const int body_pieces = rng.int_range(0, MAX(1, lvl.fin_bound / 16));
	for (int i = 0; i < body_pieces; i++) {
		r.body += pieces[rng.int_range(0, 11)];
	}
	r.cut = rng.int_range(0, (int)wire_bytes(r).size());
	return r;
}

static Vector<uint8_t> to_vector(const std::string &p_bytes) {
	Vector<uint8_t> v;
	v.resize(p_bytes.size());
	for (size_t i = 0; i < p_bytes.size(); i++) {
		v.write[i] = (uint8_t)p_bytes[i];
	}
	return v;
}

TEST_CASE("[MCP][Witness] a request parses exactly when all of it has arrived") {
	::witness::Generator<WireRequest> gen = &gen_wire_request;
	std::function<bool(const WireRequest &)> pred = [](const WireRequest &r) {
		const std::string all = wire_bytes(r);
		MCPServer::Request parsed;
		bool malformed = false;
		const bool complete = MCPServer::parse_request(to_vector(all.substr(0, r.cut)), parsed, malformed);
		if (malformed) {
			return false;
		}
		if (r.cut < (int)all.size()) {
			return !complete; // Part of a request is never routed.
		}
		if (!complete) {
			return false;
		}
		bool headers_ok = true;
		for (const std::pair<std::string, std::string> &h : r.headers) {
			headers_ok = headers_ok && String(parsed.headers.get(String::utf8(h.first.c_str()).to_lower(), "")) == String::utf8(h.second.c_str());
		}
		return headers_ok && parsed.method == String::utf8(r.method.c_str()) && parsed.path == String::utf8(r.path.c_str()) &&
				parsed.body == String::utf8(r.body.c_str(), (int)r.body.size());
	};
	const ::witness::Trial t = ::witness::resolve<WireRequest>("parse == arrived", gen, pred);
	INFO(t.message);
	CHECK(t.outcome != ::witness::Outcome::FOUND);

	SUBCASE("falsifiability: a Content-Length counted in characters, not bytes, is caught") {
		std::function<bool(const WireRequest &)> char_count = [](const WireRequest &r) {
			const String body = String::utf8(r.body.c_str(), (int)r.body.size());
			return body.length() == (int)r.body.size();
		};
		const ::witness::Trial f = ::witness::resolve<WireRequest>("characters == bytes", gen, char_count);
		CHECK(f.outcome == ::witness::Outcome::FOUND);
	}

	SUBCASE("falsifiability: incomplete requests are generated") {
		std::function<bool(const WireRequest &)> always_whole = [](const WireRequest &r) { return r.cut == (int)wire_bytes(r).size(); };
		const ::witness::Trial f = ::witness::resolve<WireRequest>("always whole", gen, always_whole);
		CHECK(f.outcome == ::witness::Outcome::FOUND);
	}
}

TEST_CASE("[MCP] bytes that can never be a request are reported as malformed") {
	MCPServer::Request parsed;
	bool malformed = false;
	CHECK_FALSE(MCPServer::parse_request(to_vector("\r\n\r\n"), parsed, malformed));
	CHECK(malformed);
	malformed = false;
	CHECK_FALSE(MCPServer::parse_request(to_vector("POST\r\n\r\n"), parsed, malformed));
	CHECK(malformed);
	malformed = false;
	CHECK_FALSE(MCPServer::parse_request(to_vector("POST /mcp HTTP/1.1\r\nContent-Length: -4\r\n\r\n"), parsed, malformed));
	CHECK(malformed);
}

// --- Origin enforcement -----------------------------------------------------

struct OriginCase {
	bool enforce = false;
	std::string origin;
};

static OriginCase gen_origin_case(::witness::RNG &rng, const ::witness::Level &) {
	static const char *origins[] = { "", "http://localhost", "http://localhost:5173", "HTTPS://LOCALHOST:8080", "http://127.0.0.1:9",
		"https://127.0.0.1", "http://[::1]:3000", "https://evil.example.com", "http://localhost.evil.example.com", "null",
		"file://", "http://192.168.1.5", "http://127.0.0.2" };
	OriginCase c;
	c.enforce = rng.int_range(0, 1) == 1;
	c.origin = origins[rng.int_range(0, 12)];
	return c;
}

// The documented rule: with enforcement on, a present Origin must start with a
// loopback scheme and host; an absent one (a command-line client) is allowed.
static bool documented_forbidden(const OriginCase &c) {
	if (!c.enforce || c.origin.empty()) {
		return false;
	}
	std::string o = c.origin;
	for (char &ch : o) {
		ch = (char)tolower(ch);
	}
	static const char *allowed[] = { "http://localhost", "https://localhost", "http://127.0.0.1", "https://127.0.0.1", "http://[::1]", "https://[::1]" };
	for (const char *prefix : allowed) {
		if (o.rfind(prefix, 0) == 0) {
			return false;
		}
	}
	return true;
}

static int route_code(const OriginCase &c) {
	Ref<MCPServer> server;
	server.instantiate();
	server->set_enforce_origin(c.enforce);
	Dictionary headers;
	if (!c.origin.empty()) {
		headers["origin"] = String::utf8(c.origin.c_str());
	}
	const Dictionary out = server->route("POST", "/mcp", headers, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}");
	return out["code"];
}

TEST_CASE("[MCP][Witness] a foreign Origin is refused only when enforcement is on") {
	::witness::Generator<OriginCase> gen = &gen_origin_case;
	std::function<bool(const OriginCase &)> pred = [](const OriginCase &c) {
		return (route_code(c) == 403) == documented_forbidden(c);
	};
	const ::witness::Trial t = ::witness::resolve<OriginCase>("403 == documented rule", gen, pred);
	INFO(t.message);
	CHECK(t.outcome != ::witness::Outcome::FOUND);

	SUBCASE("falsifiability: a 403 is reached") {
		std::function<bool(const OriginCase &)> never = [](const OriginCase &c) { return route_code(c) != 403; };
		const ::witness::Trial f = ::witness::resolve<OriginCase>("never 403", gen, never);
		CHECK(f.outcome == ::witness::Outcome::FOUND);
	}

	SUBCASE("enforcement is off by default") {
		Ref<MCPServer> server;
		server.instantiate();
		CHECK_FALSE(server->is_enforcing_origin());
	}
}

// --- Runtime port resolution ------------------------------------------------

struct PortCase {
	std::vector<std::string> args;
	std::string env;
	int fallback = 8789;
};

static std::string gen_port_text(::witness::RNG &rng) {
	switch (rng.int_range(0, 5)) {
		case 0:
			return std::to_string(rng.int_range(1, 65535));
		case 1:
			return std::to_string(rng.int_range(65536, 99999));
		case 2:
			return "0";
		case 3:
			return "-" + std::to_string(rng.int_range(1, 9000));
		case 4:
			return "abc";
		default:
			return "";
	}
}

static PortCase gen_port_case(::witness::RNG &rng, const ::witness::Level &) {
	PortCase c;
	const int n = rng.int_range(0, 4);
	for (int i = 0; i < n; i++) {
		switch (rng.int_range(0, 2)) {
			case 0:
				c.args.push_back("--mcp-port=" + gen_port_text(rng));
				break;
			case 1:
				c.args.push_back("--other=" + gen_port_text(rng));
				break;
			default:
				c.args.push_back("--mcp-port");
				break;
		}
	}
	c.env = gen_port_text(rng);
	c.fallback = rng.int_range(1024, 65535);
	return c;
}

static bool valid_port_text(const std::string &p_text, int &r_port) {
	if (p_text.empty() || p_text.size() > 6) {
		return false;
	}
	for (char ch : p_text) {
		if (ch < '0' || ch > '9') {
			return false;
		}
	}
	r_port = std::stoi(p_text);
	return r_port >= 1 && r_port <= 65535;
}

// The documented order: the first valid --mcp-port=, then a valid GODOT_MCP_PORT, then the setting.
static int documented_port(const PortCase &c) {
	int port = 0;
	for (const std::string &arg : c.args) {
		if (arg.rfind("--mcp-port=", 0) == 0 && valid_port_text(arg.substr(11), port)) {
			return port;
		}
	}
	if (valid_port_text(c.env, port)) {
		return port;
	}
	return c.fallback;
}

static int resolved_port(const PortCase &c) {
	List<String> args;
	for (const std::string &arg : c.args) {
		args.push_back(String::utf8(arg.c_str()));
	}
	return MCPRuntime::resolve_port(args, String::utf8(c.env.c_str()), c.fallback);
}

TEST_CASE("[MCP][Witness] the runtime port follows --mcp-port, then GODOT_MCP_PORT, then the setting") {
	::witness::Generator<PortCase> gen = &gen_port_case;
	std::function<bool(const PortCase &)> pred = [](const PortCase &c) { return resolved_port(c) == documented_port(c); };
	const ::witness::Trial t = ::witness::resolve<PortCase>("port == documented order", gen, pred);
	INFO(t.message);
	CHECK(t.outcome != ::witness::Outcome::FOUND);

	SUBCASE("falsifiability: the environment variable does win sometimes") {
		std::function<bool(const PortCase &)> env_never = [](const PortCase &c) {
			int port = 0;
			const bool env_valid = valid_port_text(c.env, port);
			return !(env_valid && resolved_port(c) == port && port != c.fallback);
		};
		const ::witness::Trial f = ::witness::resolve<PortCase>("env never wins", gen, env_never);
		CHECK(f.outcome == ::witness::Outcome::FOUND);
	}

	SUBCASE("the bridge runs only when asked for") {
		List<String> none;
		List<String> with_port;
		with_port.push_back("--mcp-port=9000");
		List<String> bare_flag;
		bare_flag.push_back("--mcp-port");
		CHECK_FALSE(MCPRuntime::is_requested(false, none, ""));
		CHECK(MCPRuntime::is_requested(true, none, ""));
		CHECK(MCPRuntime::is_requested(false, with_port, ""));
		CHECK(MCPRuntime::is_requested(false, none, "9001"));
		CHECK_FALSE(MCPRuntime::is_requested(false, bare_flag, ""));
	}
}

// --- Backpressure over real sockets -----------------------------------------

static int read_status(const Ref<StreamPeerTCP> &p_peer) {
	// The server writes the whole response and closes; read until the status line is in.
	String text;
	for (int i = 0; i < 200 && !text.contains("\r\n"); i++) {
		p_peer->poll();
		const int available = p_peer->get_available_bytes();
		if (available > 0) {
			Vector<uint8_t> chunk;
			chunk.resize(available);
			p_peer->get_data(chunk.ptrw(), available);
			text += String::utf8((const char *)chunk.ptr(), chunk.size());
		} else {
			OS::get_singleton()->delay_usec(1000);
		}
	}
	const Vector<String> parts = text.split(" ", false, 2);
	return parts.size() >= 2 ? (int)parts[1].to_int() : 0;
}

TEST_CASE("[MCP][Socket] a burst past the buffer is refused with 503 and the rest is routed 16 per poll") {
	Ref<MCPServer> server;
	server.instantiate();
	const int port = 20000 + (OS::get_singleton()->get_process_id() % 20000);
	REQUIRE(server->start(port) == OK);

	const int burst = MCPServer::BUFFER_CAPACITY + 44;
	const String body = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}";
	const String request = "POST /mcp HTTP/1.1\r\nContent-Length: " + itos(body.utf8().length()) + "\r\n\r\n" + body;
	const CharString request_utf8 = request.utf8();

	// One client at a time: the listen backlog is 8, and a burst of connections past it is a TCP
	// matter (dropped handshakes, retried seconds later), not the buffer's. Ingesting routes nothing,
	// so every request stays in the buffer or is refused there.
	Vector<Ref<StreamPeerTCP>> peers;
	for (int i = 0; i < burst; i++) {
		Ref<StreamPeerTCP> peer;
		peer.instantiate();
		REQUIRE(peer->connect_to_host(IPAddress("127.0.0.1"), port) == OK);
		peers.push_back(peer);
		bool sent = false;
		const uint64_t deadline = OS::get_singleton()->get_ticks_msec() + 5000;
		while (OS::get_singleton()->get_ticks_msec() < deadline) {
			server->ingest();
			if (!sent) {
				peer->poll();
				if (peer->get_status() == StreamPeerTCP::STATUS_CONNECTED) {
					peer->put_data((const uint8_t *)request_utf8.get_data(), request_utf8.length());
					sent = true;
				}
			}
			if ((uint64_t)server->get_pending_count() + server->get_refused_count() == (uint64_t)(i + 1)) {
				break;
			}
			OS::get_singleton()->delay_usec(200);
		}
		REQUIRE((uint64_t)server->get_pending_count() + server->get_refused_count() == (uint64_t)(i + 1));
	}
	CHECK(server->get_pending_count() == MCPServer::BUFFER_CAPACITY);
	CHECK(server->get_refused_count() == (uint64_t)(burst - MCPServer::BUFFER_CAPACITY));

	int polls = 0;
	// Each poll routes exactly the budget until the buffer is empty.
	while (server->get_pending_count() > 0) {
		const int before = server->get_pending_count();
		server->poll();
		polls++;
		CHECK(before - server->get_pending_count() == MIN(before, MCPServer::SUBMIT_PER_POLL));
	}
	CHECK(polls == MCPServer::BUFFER_CAPACITY / MCPServer::SUBMIT_PER_POLL);

	int ok = 0;
	int busy = 0;
	for (const Ref<StreamPeerTCP> &peer : peers) {
		const int status = read_status(peer);
		ok += status == 200 ? 1 : 0;
		busy += status == 503 ? 1 : 0;
	}
	CHECK(ok == MCPServer::BUFFER_CAPACITY);
	CHECK(busy == burst - MCPServer::BUFFER_CAPACITY);
	server->stop();
}

} // namespace TestMCPWitness
