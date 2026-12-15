/**************************************************************************/
/*  mcp_runtime.h                                                         */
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

#include "mcp_server.h"

#include "core/templates/list.h"
#include "scene/main/node.h"

// The MCP server inside a running game: the same protocol and commands as the
// editor plugin, over the game's live scene instead of the edited one. Editor
// commands answer with an error. It is opt-in: the network/mcp/runtime_enabled
// project setting, a --mcp-port=NNNN user argument after --, or GODOT_MCP_PORT.
//
// It listens on 8789, not the editor's 8788: a game is most often started from an
// open editor, and with one port the game lost the bind while an MCP client went
// on talking to the editor.
class MCPRuntime : public Node {
	GDCLASS(MCPRuntime, Node);

	Ref<MCPServer> server;
	int port = 0;

	static bool install_attempted;
	static void _install();

protected:
	void _notification(int p_what);

public:
	static constexpr int DEFAULT_PORT = 8789;

	// --mcp-port=NNNN wins, then GODOT_MCP_PORT, then p_default. A value that is not
	// a port from 1 to 65535 is skipped.
	static int resolve_port(const List<String> &p_user_args, const String &p_env, int p_default);
	static bool is_requested(bool p_setting_enabled, const List<String> &p_user_args, const String &p_env);
	static void register_install_callback();

	Ref<MCPServer> get_server() const { return server; }
	int get_port() const { return port; }

	MCPRuntime();
};
