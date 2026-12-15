/**************************************************************************/
/*  mcp_runtime.cpp                                                       */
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

#include "mcp_runtime.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

bool MCPRuntime::install_attempted = false;

static bool _valid_port(int64_t p_port) {
	return p_port >= 1 && p_port <= 65535;
}

int MCPRuntime::resolve_port(const List<String> &p_user_args, const String &p_env, int p_default) {
	for (const String &arg : p_user_args) {
		if (arg.begins_with("--mcp-port=")) {
			const String value = arg.get_slice("=", 1);
			if (value.is_valid_int() && _valid_port(value.to_int())) {
				return (int)value.to_int();
			}
		}
	}
	if (p_env.is_valid_int() && _valid_port(p_env.to_int())) {
		return (int)p_env.to_int();
	}
	return p_default;
}

bool MCPRuntime::is_requested(bool p_setting_enabled, const List<String> &p_user_args, const String &p_env) {
	if (p_setting_enabled || !p_env.is_empty()) {
		return true;
	}
	for (const String &arg : p_user_args) {
		if (arg.begins_with("--mcp-port=")) {
			return true;
		}
	}
	return false;
}

// Runs from SceneTree's idle callbacks. It acts once per process: the editor has
// its own plugin, and a game that did not ask for the server never gets one.
void MCPRuntime::_install() {
	if (install_attempted) {
		return;
	}
	install_attempted = true;
	if (Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	const bool enabled = GLOBAL_GET("network/mcp/runtime_enabled");
	if (!is_requested(enabled, OS::get_singleton()->get_cmdline_user_args(), OS::get_singleton()->get_environment("GODOT_MCP_PORT"))) {
		return;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr || tree->get_root() == nullptr) {
		return;
	}
	// Internal, so the scene tree the commands report does not show it.
	tree->get_root()->call_deferred("add_child", memnew(MCPRuntime), false, (int)Node::INTERNAL_MODE_BACK);
}

void MCPRuntime::register_install_callback() {
	SceneTree::add_idle_callback(&MCPRuntime::_install);
}

MCPRuntime::MCPRuntime() {
	server.instantiate();
	set_name("MCPRuntime");
	// A paused game still answers.
	set_process_mode(PROCESS_MODE_ALWAYS);
}

void MCPRuntime::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			port = resolve_port(OS::get_singleton()->get_cmdline_user_args(), OS::get_singleton()->get_environment("GODOT_MCP_PORT"), GLOBAL_GET("network/mcp/runtime_port"));
			const Error err = server->start(port);
			if (err != OK) {
				// Say what probably holds the port: it was almost always the editor
				// plugin or an earlier run of the same game, not a firewall.
				print_error(vformat("MCP: the runtime bridge could not listen on 127.0.0.1:%d (error %d). Something else holds the port (the editor plugin uses %d); set --mcp-port= or GODOT_MCP_PORT.", port, err, MCPServer::DEFAULT_PORT));
			} else {
				print_line(vformat("MCP: runtime bridge listening on http://127.0.0.1:%d/mcp", port));
			}
			set_process(true);
		} break;

		case NOTIFICATION_EXIT_TREE: {
			server->stop();
		} break;

		case NOTIFICATION_PROCESS: {
			if (!server->is_listening()) {
				return;
			}
			SceneTree *tree = get_tree();
			Node *scene = tree->get_current_scene();
			server->get_protocol()->get_commands()->set_root(scene != nullptr ? scene : (Node *)tree->get_root());
			server->poll();
		} break;

		default:
			break;
	}
}
