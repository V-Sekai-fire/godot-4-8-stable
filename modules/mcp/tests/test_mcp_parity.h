/**************************************************************************/
/*  test_mcp_parity.h                                                     */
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

// The GDScript addon's command, parity and adversarial suites, ported. The keys
// each command answers with are the contract MCP clients were written against.

#include "../mcp_commands.h"
#include "../mcp_protocol.h"
#include "../mcp_server.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "main/performance.h"
#include "scene/3d/node_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

#ifdef MODULE_GDSCRIPT_ENABLED
#include "modules/gdscript/gdscript.h"
#endif

namespace TestMCPParity {

static Dictionary args() {
	return Dictionary();
}

template <typename... R>
static Dictionary args(const char *p_key, const Variant &p_value, R... p_rest) {
	Dictionary d = args(p_rest...);
	d[p_key] = p_value;
	return d;
}

static Array list(std::initializer_list<Variant> p_values) {
	Array a;
	for (const Variant &v : p_values) {
		a.push_back(v);
	}
	return a;
}

static bool is_err(const Variant &p_value) {
	return p_value.get_type() == Variant::DICTIONARY && bool(Dictionary(p_value).get("__error__", false));
}

static bool has_value(const Variant &p_array, const Variant &p_value) {
	return p_array.get_type() == Variant::ARRAY ? Array(p_array).has(p_value) : PackedStringArray(p_array).has(p_value);
}

// run_script compiles GDScript, and the test runner starts with no language set up.
struct GDScriptScope {
#ifdef MODULE_GDSCRIPT_ENABLED
	GDScriptScope() { GDScriptLanguage::get_singleton()->init(); }
	~GDScriptScope() {
		GDScriptLanguage::get_singleton()->finish();
		ScriptServer::global_classes_clear();
	}
#endif
};

// get_performance reads the Performance singleton, which the test runner does not create.
struct PerformanceScope {
	Performance *created = nullptr;
	PerformanceScope() {
		if (Performance::get_singleton() == nullptr) {
			created = memnew(Performance);
		}
	}
	~PerformanceScope() {
		if (created != nullptr) {
			memdelete(created);
		}
	}
};

// A writable folder for the file commands: user:// needs a project, and the runner has none.
static String scratch_dir() {
	const String dir = TestUtils::get_temp_path("mcp");
	DirAccess::make_dir_recursive_absolute(dir);
	return dir;
}

struct Scene {
	Ref<MCPCommands> commands;
	Node3D *root = nullptr;
	ObjectID id;

	Scene(std::initializer_list<const char *> p_children) {
		commands.instantiate();
		root = memnew(Node3D);
		root->set_name("Root");
		for (const char *name : p_children) {
			Node3D *child = memnew(Node3D);
			child->set_name(name);
			root->add_child(child);
		}
		SceneTree::get_singleton()->get_root()->add_child(root);
		commands->set_root(root);
		id = root->get_instance_id();
	}
	~Scene() {
		if (ObjectDB::get_instance(id) != nullptr) {
			memdelete(root);
		}
	}
	ObjectID root_id() const { return id; }
	Dictionary run(const String &p_cmd, const Dictionary &p_args = Dictionary()) { return commands->dispatch(p_cmd, p_args); }
};

TEST_CASE("[SceneTree][MCP] commands: the scene, properties, reflection and scripts") {
	Scene s({ "Child" });
	GDScriptScope gdscript;
	PerformanceScope performance;

	CHECK(bool(s.run("ping")["pong"]));

	const Dictionary tree = s.run("get_scene_tree");
	CHECK(tree["name"] == Variant("Root"));
	const Array children = tree["children"];
	REQUIRE(children.size() == 1);
	CHECK(Dictionary(children[0])["name"] == Variant("Child"));
	CHECK(Dictionary(children[0])["path"] == Variant("Child"));

	const Dictionary made = s.run("create_node", args("parent", ".", "type", "Node3D", "name", "Made"));
	CHECK_FALSE(is_err(made));
	CHECK(made["created"] == Variant("Made"));
	CHECK(s.root->get_node_or_null(NodePath("Made")) != nullptr);
	CHECK(is_err(s.run("create_node", args("parent", ".", "type", "NotARealClass"))));

	Dictionary tagged;
	tagged["__t__"] = "Vector3";
	tagged["x"] = 1;
	tagged["y"] = 2;
	tagged["z"] = 3;
	s.run("set_property", args("path", "Child", "property", "position", "value", tagged));
	const Dictionary read = s.run("get_property", args("path", "Child", "property", "position"))["value"];
	CHECK(read["__t__"] == Variant("Vector3"));
	CHECK(double(read["x"]) == doctest::Approx(1));
	CHECK(double(read["z"]) == doctest::Approx(3));

	s.run("set_property", args("path", "Child", "property", "position", "value", list({ 4, 5, 6 })));
	const Dictionary read_array = s.run("get_property", args("path", "Child", "property", "position"))["value"];
	CHECK(double(read_array["z"]) == doctest::Approx(6));

	CHECK(s.run("call_method", args("path", ".", "method", "get_class", "args", Array()))["value"] == Variant("Node3D"));
	CHECK(is_err(s.run("call_method", args("path", ".", "method", "no_such_method"))));
	CHECK(Array(s.run("list_methods", args("path", "."))["members"]).size() > 0);
	CHECK(Array(s.run("list_properties", args("path", "."))["members"]).size() > 0);

	CHECK(int(s.run("run_script", args("source", "return 2 + 3"))["value"]) == 5);
	CHECK(String(s.run("run_script", args("source", "return root.name"))["value"]) == "Root");
	CHECK(is_err(s.run("run_script", args("source", "this is not gdscript !!!"))));

	const Dictionary perf = s.run("get_performance")["monitors"];
	CHECK(perf.has("object_count"));
	CHECK(perf.has("fps"));
	CHECK(Dictionary(s.run("get_performance", args("monitors", list({ "fps" })))["monitors"]).size() == 1);

	CHECK_FALSE(is_err(s.run("reparent_node", args("path", "Made", "new_parent", "Child"))));
	CHECK(s.root->get_node_or_null(NodePath("Child/Made")) != nullptr);
	CHECK_FALSE(is_err(s.run("delete_node", args("path", "Child/Made"))));
	CHECK(is_err(s.run("delete_node", args("path", "."))));

	CHECK(is_err(s.run("bogus_cmd")));
	CHECK(is_err(s.run("save_scene")));
	CHECK(is_err(s.run("screenshot")));
}

TEST_CASE("[SceneTree][MCP] parity: files, hierarchy, ClassDB, signals and diagnostics") {
	Scene s({ "A", "B" });
	Node *b = s.root->get_node(NodePath("B"));

	const String tmp = scratch_dir();
	const String scratch = tmp.path_join("_mcp_test.txt");
	CHECK_FALSE(is_err(s.run("write_file", args("path", scratch, "text", "hello"))));
	CHECK(bool(s.run("file_exists", args("path", scratch))["exists"]));
	CHECK(s.run("read_file", args("path", scratch))["text"] == Variant("hello"));
	CHECK_FALSE(is_err(s.run("delete_file", args("path", scratch))));
	CHECK_FALSE(bool(s.run("file_exists", args("path", scratch))["exists"]));
	CHECK(is_err(s.run("read_file", args("path", tmp.path_join("does_not_exist.xyz")))));

	const String dir = tmp.path_join("_mcpd");
	s.run("make_dir", args("path", dir));
	s.run("write_file", args("path", dir.path_join("a.txt"), "text", "hi"));
	CHECK(has_value(s.run("list_dir", args("path", dir))["files"], "a.txt"));
	CHECK(Array(s.run("find_files", args("root", dir, "ext", ".txt"))["files"]).size() >= 1);
	CHECK_FALSE(is_err(s.run("copy_file", args("from", dir.path_join("a.txt"), "to", dir.path_join("b.txt")))));
	CHECK(bool(s.run("file_exists", args("path", dir.path_join("b.txt")))["exists"]));
	CHECK_FALSE(is_err(s.run("move_file", args("from", dir.path_join("b.txt"), "to", dir.path_join("c.txt")))));
	CHECK(bool(s.run("file_exists", args("path", dir.path_join("c.txt")))["exists"]));
	s.run("delete_file", args("path", dir.path_join("a.txt")));
	s.run("delete_file", args("path", dir.path_join("c.txt")));

	const String script_path = tmp.path_join("_t.gd");
	const String scene_path = tmp.path_join("_t.tscn");
	CHECK_FALSE(is_err(s.run("create_script", args("path", script_path, "source", "extends Node\n"))));
	CHECK_FALSE(is_err(s.run("create_scene", args("path", scene_path, "root_type", "Node3D", "root_name", "S"))));
	CHECK_FALSE(is_err(s.run("instance_scene", args("scene", scene_path, "parent", "."))));
	CHECK(s.root->get_node_or_null(NodePath("S")) != nullptr);
	CHECK(is_err(s.run("instance_scene", args("scene", script_path, "parent", "."))));
	s.run("delete_file", args("path", script_path));
	s.run("delete_file", args("path", scene_path));

	CHECK_FALSE(is_err(s.run("create_resource", args("class", "Resource", "path", tmp.path_join("_r.tres")))));
	CHECK(is_err(s.run("create_resource", args("class", "Node3D", "path", tmp.path_join("_x.tres")))));
	s.run("delete_file", args("path", tmp.path_join("_r.tres")));

	CHECK(s.run("get_project_setting", args("setting", "application/config/name"))["value"] == GLOBAL_GET("application/config/name"));

	const Dictionary duplicated = s.run("duplicate_node", args("path", "A"));
	CHECK_FALSE(is_err(duplicated));
	CHECK(s.root->get_node_or_null(NodePath(String(duplicated["duplicated"]))) != nullptr);
	s.run("move_child", args("path", "B", "to_index", 0));
	CHECK(b->get_index() == 0);
	s.run("add_to_group", args("path", "A", "group", "team"));
	CHECK(has_value(s.run("get_nodes_in_group", args("group", "team"))["nodes"], "A"));
	s.run("remove_from_group", args("path", "A", "group", "team"));
	CHECK_FALSE(has_value(s.run("get_nodes_in_group", args("group", "team"))["nodes"], "A"));
	CHECK(Array(s.run("find_nodes", args("type", "Node3D"))["nodes"]).size() >= 2);
	CHECK(int(s.run("get_node_count")["count"]) >= 3);

	CHECK(bool(s.run("class_exists", args("class", "Node3D"))["exists"]));
	CHECK_FALSE(bool(s.run("class_exists", args("class", "Nope"))["exists"]));
	CHECK(has_value(s.run("get_class_methods", args("class", "Node"))["members"], "add_child"));
	CHECK(Array(s.run("get_class_properties", args("class", "Node3D"))["members"]).size() > 0);
	CHECK(has_value(s.run("list_signals", args("path", "A"))["signals"], "tree_entered"));
	CHECK_FALSE(is_err(s.run("emit_signal", args("path", "A", "signal", "renamed"))));
	CHECK(String(s.run("call_singleton", args("singleton", "OS", "method", "get_name", "args", Array()))["value"]) != "");
	CHECK(is_err(s.run("call_singleton", args("singleton", "Nope", "method", "x"))));

	CHECK(Array(s.run("list_monitors")["monitors"]).size() >= 8);
	CHECK(s.run("get_memory_info").has("static"));
	CHECK(s.run("get_os_info").has("name"));
	CHECK(s.run("get_video_info").has("adapter"));
	CHECK(s.run("get_render_info").has("draw_calls"));
}

TEST_CASE("[SceneTree][MCP] adversarial input returns an answer and never takes the scene down") {
	Ref<MCPCommands> bare;
	bare.instantiate();
	SUBCASE("every scene command with no root and no arguments answers") {
		for (const char *cmd : { "get_scene_tree", "get_node", "get_property", "set_property", "call_method", "list_methods",
					 "list_properties", "create_node", "delete_node", "reparent_node", "duplicate_node", "move_child", "find_nodes",
					 "get_node_count", "get_nodes_in_group", "add_to_group", "list_signals", "emit_signal", "instance_scene",
					 "save_branch_as_scene", "get_class_methods" }) {
			INFO(cmd);
			const Dictionary out = bare->dispatch(cmd, Dictionary());
			CHECK((out.is_empty() || out.size() > 0)); // It returned; a crash would end the run.
		}
	}
	SUBCASE("editor-only commands error when there is no editor") {
		for (const char *cmd : { "save_scene", "open_scene", "play_main", "stop", "is_playing", "screenshot", "get_editor_setting" }) {
			INFO(cmd);
			CHECK(is_err(bare->dispatch(cmd, Dictionary())));
		}
	}

	SUBCASE("garbage JSON-RPC messages") {
		Ref<MCPProtocol> protocol;
		protocol.instantiate();
		bool has_response = false;
		CHECK(protocol->handle_rpc(Variant(), has_response).has("error"));
		CHECK(protocol->handle_rpc(Array(), has_response).has("error"));
		CHECK(protocol->handle_rpc(42, has_response).has("error"));
		protocol->handle_rpc(Dictionary(), has_response);
		CHECK_FALSE(has_response);
		CHECK(protocol->handle_rpc(args("method", "tools/call", "id", 1, "params", "nope"), has_response).has("error"));
		const Dictionary bad_arguments = protocol->handle_rpc(args("method", "tools/call", "id", 1, "params", args("name", "get_node", "arguments", "nope")), has_response);
		REQUIRE(bad_arguments.has("result"));
		CHECK(bool(Dictionary(bad_arguments["result"])["isError"]));
	}

	SUBCASE("hostile bodies always get a status") {
		Ref<MCPServer> server;
		server.instantiate();
		for (const char *body : { "", "[]", "12345", "true", "null", "{bad json", "{\"jsonrpc\":\"2.0\"}", " " }) {
			INFO(body);
			const Dictionary out = server->route("POST", "/mcp", Dictionary(), body);
			CHECK(int(out["code"]) >= 200);
		}
	}

	SUBCASE("the scene survives the dangerous calls") {
		Scene s({ "Kid" });
		GDScriptScope gdscript;
		Node *kid = s.root->get_node(NodePath("Kid"));
		const ObjectID kid_id = kid->get_instance_id();
		CHECK(is_err(s.run("call_method", args("path", ".", "method", "free"))));
		CHECK(is_err(s.run("call_method", args("path", "Kid", "method", "queue_free"))));
		CHECK(ObjectDB::get_instance(s.root_id()) != nullptr);
		CHECK(ObjectDB::get_instance(kid_id) != nullptr);

		s.run("create_node", args("parent", ".", "type", "Node3D", "name", "A"));
		CHECK_FALSE(is_err(s.run("move_child", args("path", "A", "to_index", 99999))));
		CHECK_FALSE(is_err(s.run("move_child", args("path", "A", "to_index", -5))));

		Dictionary cyclic;
		cyclic["self"] = cyclic;
		CHECK(s.commands->to_json(cyclic).get_type() != Variant::NIL);
		cyclic.clear(); // Break the cycle so the dictionary can be freed.

		CHECK_FALSE(is_err(s.run("get_scene_tree", args("max_depth", 1000000000))));
		CHECK_FALSE(is_err(s.run("call_method", args("path", ".", "method", "get_class", "args", "notarray"))));

		CHECK(is_err(s.run("create_node", args("parent", ".", "type", "RefCounted"))));
		CHECK(is_err(s.run("create_node", args("parent", ".", "type", "Resource"))));
		CHECK(is_err(s.run("create_node", args("parent", ".", "type", "Object"))));

		CHECK_FALSE(is_err(s.run("run_script", args("source", "var d = {}\nd.self = d\nreturn d"))));
		CHECK_FALSE(is_err(s.run("set_property", args("path", "Kid", "property", "position", "value", "not a vector"))));
		CHECK_FALSE(is_err(s.run("set_property", args("path", "Kid", "property", "nonexistent_prop", "value", 5))));

		s.run("create_node", args("parent", "A", "type", "Node3D", "name", "Sub"));
		s.run("reparent_node", args("path", "A", "new_parent", "A/Sub"));
		CHECK(ObjectDB::get_instance(s.root_id()) != nullptr);
		CHECK(ObjectDB::get_instance(kid_id) != nullptr);

		s.run("run_script", args("source", "return [0][7]")); // A runtime error returns.
		CHECK(is_err(s.run("connect_signal", args("path", "Kid", "signal", "no_such_signal", "target", "Kid", "method", "queue_free"))));
		CHECK(is_err(s.run("connect_signal", args("path", "Kid", "signal", "tree_entered", "target", "Ghost", "method", "x"))));
	}
}

} // namespace TestMCPParity
