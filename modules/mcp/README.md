# mcp

Drive Godot from an MCP client over streamable HTTP (`POST /mcp`, JSON-RPC 2.0). The
module replaces the GDScript `vsekai_godot_mcp` addon (formerly `modules/godot_mcp`, and
before that the `transport-godot-mcp` repository) with the same commands and protocol.

## Two servers, two ports

- **Editor:** `MCPEditorPlugin` starts with the editor and listens on `127.0.0.1:8788`
  (project setting `editor/mcp/port`). Commands act on the scene being edited.
- **Running game:** `MCPRuntime` listens on `127.0.0.1:8789`. It is off unless asked for:
  set `network/mcp/runtime_enabled`, pass `--mcp-port=NNNN` after `--`, or set
  `GODOT_MCP_PORT`. The port comes from `--mcp-port=`, then `GODOT_MCP_PORT`, then
  `network/mcp/runtime_port`. Commands act on the current scene; editor commands answer
  with an error. It keeps answering while the game is paused.

The ports differ because a game is usually started from an open editor; with one port
the game lost the bind and a client went on talking to the editor.

## Constant work per frame

Each poll accepts connections and parses complete requests into a 256-slot FIFO buffer,
then routes at most 16 of them. A request that finds the buffer full is answered at once
with `503`. Origin checking against DNS rebinding is available
(`MCPServer::set_enforce_origin`) and off by default, as in the reference MCP SDKs; the
servers bind to loopback only.

## Tests

Build an editor with `tests=yes` and run `--test --test-case="*MCP*"` from the source
root. `tests/test_mcp.h` covers the protocol and routing, `tests/test_mcp_parity.h` the
commands (ported from the addon's GDScript suites), and `tests/test_mcp_witness.h`
witness-cpp properties: the buffer against a model, request parsing as bytes arrive,
Origin enforcement, port resolution, and a socket burst that checks the 503 refusals and
the per-poll budget.
