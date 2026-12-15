/**************************************************************************/
/*  mcp_server.cpp                                                        */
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

#include "mcp_server.h"

#include "core/io/ip.h"
#include "core/io/json.h"

MCPServer::MCPServer() {
	server.instantiate();
	protocol.instantiate();
}

Error MCPServer::start(int p_port, const String &p_host) {
	return server->listen(p_port, IPAddress(p_host));
}

void MCPServer::stop() {
	for (Client &client : clients) {
		if (client.peer.is_valid()) {
			client.peer->disconnect_from_host();
		}
	}
	clients.clear();
	for (const Request &request : pending.submit(BUFFER_CAPACITY)) {
		if (request.peer.is_valid()) {
			request.peer->disconnect_from_host();
		}
	}
	server->stop();
}

bool MCPServer::is_listening() const {
	return server->is_listening();
}

bool MCPServer::origin_allowed(const String &p_origin) {
	const String origin = p_origin.to_lower();
	return origin.begins_with("http://localhost") || origin.begins_with("https://localhost") ||
			origin.begins_with("http://127.0.0.1") || origin.begins_with("https://127.0.0.1") ||
			origin.begins_with("http://[::1]") || origin.begins_with("https://[::1]");
}

Dictionary MCPServer::route(const String &p_method, const String &p_path, const Dictionary &p_headers, const String &p_body) {
	Dictionary out;

	// An absent Origin (a command-line client) is always allowed.
	if (enforce_origin) {
		const String origin = p_headers.get("origin", "");
		if (!origin.is_empty() && !origin_allowed(origin)) {
			out["code"] = 403;
			out["ctype"] = "text/plain";
			out["body"] = "forbidden origin";
			return out;
		}
	}

	if (p_method == "OPTIONS") {
		out["code"] = 204;
		out["ctype"] = "text/plain";
		out["body"] = "";
		return out;
	}
	if (!p_path.begins_with("/mcp")) {
		out["code"] = 404;
		out["ctype"] = "text/plain";
		out["body"] = "not found";
		return out;
	}
	if (p_method == "DELETE") {
		// Stateless: no sessions to terminate.
		out["code"] = 405;
		out["ctype"] = "text/plain";
		out["body"] = "session termination not supported";
		return out;
	}
	if (p_method == "GET") {
		out["code"] = 405;
		out["ctype"] = "text/plain";
		out["body"] = "no server stream";
		return out;
	}
	if (p_method != "POST") {
		out["code"] = 405;
		out["ctype"] = "text/plain";
		out["body"] = "method not allowed";
		return out;
	}

	const String version = p_headers.get("mcp-protocol-version", "");
	if (!version.is_empty() && version != "2025-06-18" && version != "2025-03-26") {
		out["code"] = 400;
		out["ctype"] = "application/json";
		out["body"] = JSON::stringify(MCPProtocol::parse_error_response(-32600, "unsupported MCP-Protocol-Version: " + version));
		return out;
	}

	const Variant request = JSON::parse_string(p_body);
	if (request.get_type() == Variant::NIL && !p_body.strip_edges().is_empty()) {
		out["code"] = 200;
		out["ctype"] = "application/json";
		out["body"] = JSON::stringify(MCPProtocol::parse_error_response(-32700, "parse error"));
		return out;
	}

	bool has_response = false;
	const Dictionary response = protocol->handle_rpc(request, has_response);
	if (!has_response) {
		out["code"] = 202;
		out["ctype"] = "text/plain";
		out["body"] = "";
		return out;
	}

	const String text = JSON::stringify(response);
	if (String(p_headers.get("accept", "")).contains("text/event-stream")) {
		out["code"] = 200;
		out["ctype"] = "text/event-stream";
		out["body"] = "event: message\ndata: " + text + "\n\n";
		return out;
	}
	out["code"] = 200;
	out["ctype"] = "application/json";
	out["body"] = text;
	return out;
}

void MCPServer::_write(const Ref<StreamPeerTCP> &p_peer, const Dictionary &p_response) {
	const int code = p_response.get("code", 200);
	const String ctype = p_response.get("ctype", "text/plain");
	const CharString body = String(p_response.get("body", "")).utf8();

	String status = "200 OK";
	switch (code) {
		case 202:
			status = "202 Accepted";
			break;
		case 204:
			status = "204 No Content";
			break;
		case 400:
			status = "400 Bad Request";
			break;
		case 403:
			status = "403 Forbidden";
			break;
		case 404:
			status = "404 Not Found";
			break;
		case 405:
			status = "405 Method Not Allowed";
			break;
		case 503:
			status = "503 Service Unavailable";
			break;
		default:
			break;
	}

	String header = "HTTP/1.1 " + status + "\r\n";
	header += "Content-Type: " + ctype + "\r\n";
	header += "Content-Length: " + itos(body.length()) + "\r\n";
	header += "Access-Control-Allow-Origin: *\r\n";
	header += "Access-Control-Allow-Headers: *\r\n";
	header += "Access-Control-Allow-Methods: GET, POST, DELETE, OPTIONS\r\n";
	header += "Connection: close\r\n\r\n";

	const CharString header_utf8 = header.utf8();
	p_peer->put_data((const uint8_t *)header_utf8.get_data(), header_utf8.length());
	if (body.length() > 0) {
		p_peer->put_data((const uint8_t *)body.get_data(), body.length());
	}
	p_peer->disconnect_from_host();
}

bool MCPServer::parse_request(const Vector<uint8_t> &p_bytes, Request &r_request, bool &r_malformed) {
	r_malformed = false;
	const uint8_t *bytes = p_bytes.ptr();
	const int size = p_bytes.size();

	int split = -1;
	for (int i = 0; i + 3 < size; i++) {
		if (bytes[i] == '\r' && bytes[i + 1] == '\n' && bytes[i + 2] == '\r' && bytes[i + 3] == '\n') {
			split = i;
			break;
		}
	}
	if (split < 0) {
		return false; // The header block has not fully arrived.
	}

	const String head = String::utf8((const char *)bytes, split);
	const Vector<String> lines = head.split("\r\n", false);
	if (lines.is_empty()) {
		r_malformed = true;
		return false;
	}
	const Vector<String> request_line = lines[0].split(" ", false);
	if (request_line.size() < 2) {
		r_malformed = true;
		return false;
	}

	Dictionary headers;
	for (int i = 1; i < lines.size(); i++) {
		const int colon = lines[i].find_char(':');
		if (colon <= 0) {
			continue;
		}
		headers[lines[i].substr(0, colon).strip_edges().to_lower()] = lines[i].substr(colon + 1).strip_edges();
	}

	// Content-Length counts bytes, so the body is measured and cut in bytes.
	const int64_t content_length = headers.has("content-length") ? String(headers["content-length"]).to_int() : 0;
	if (content_length < 0) {
		r_malformed = true;
		return false;
	}
	const int body_start = split + 4;
	if ((int64_t)(size - body_start) < content_length) {
		return false; // The body has not fully arrived.
	}

	r_request.method = request_line[0];
	r_request.path = request_line[1];
	r_request.headers = headers;
	r_request.body = String::utf8((const char *)bytes + body_start, (int)content_length);
	return true;
}

void MCPServer::ingest() {
	// Parsing is cheap; routing, which runs the commands, waits for poll()'s budget.
	while (server->is_connection_available()) {
		Client client;
		client.peer = server->take_connection();
		clients.push_back(client);
	}

	List<Client>::Element *next = nullptr;
	for (List<Client>::Element *element = clients.front(); element != nullptr; element = next) {
		next = element->next();
		Client &client = element->get();
		if (client.peer.is_null()) {
			clients.erase(element);
			continue;
		}
		client.peer->poll();
		if (client.peer->get_status() != StreamPeerTCP::STATUS_CONNECTED) {
			clients.erase(element);
			continue;
		}

		const int available = client.peer->get_available_bytes();
		if (available > 0) {
			Vector<uint8_t> chunk;
			chunk.resize(available);
			if (client.peer->get_data(chunk.ptrw(), available) == OK) {
				client.buffer.append_array(chunk);
			}
		}

		Request request;
		bool malformed = false;
		if (!parse_request(client.buffer, request, malformed)) {
			if (malformed) {
				client.peer->disconnect_from_host();
				clients.erase(element);
			}
			continue;
		}
		request.peer = client.peer;
		clients.erase(element);
		if (!pending.record(request)) {
			// The buffer is full: answer now instead of queueing without bound.
			Dictionary busy;
			busy["code"] = 503;
			busy["ctype"] = "text/plain";
			busy["body"] = "server busy";
			_write(request.peer, busy);
		}
	}
}

void MCPServer::poll() {
	ingest();
	// Constant work: route at most SUBMIT_PER_POLL requests, oldest first.
	for (const Request &request : pending.submit(SUBMIT_PER_POLL)) {
		_write(request.peer, route(request.method, request.path, request.headers, request.body));
	}
}
