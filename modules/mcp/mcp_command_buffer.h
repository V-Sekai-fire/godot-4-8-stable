/**************************************************************************/
/*  mcp_command_buffer.h                                                  */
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

#include "core/templates/local_vector.h"

// Constant-work command buffer for the MCP server. A burst of requests must not
// stall a frame, so ingestion and execution are split: requests are recorded
// into a fixed-capacity ring (bounded memory, and an explicit refusal when it is
// full), and each frame submits at most a fixed budget of them in FIFO order.
template <typename T>
class MCPCommandBuffer {
	LocalVector<T> ring;
	uint32_t head = 0; // Next slot to write.
	uint32_t tail = 0; // Next slot to read.
	uint32_t size = 0;
	uint64_t dropped = 0; // Records refused because the ring was full.

public:
	explicit MCPCommandBuffer(uint32_t p_capacity = 256) {
		ring.resize(p_capacity > 0 ? p_capacity : 1);
	}

	uint32_t capacity() const { return ring.size(); }
	uint32_t pending() const { return size; }
	bool is_full() const { return size >= ring.size(); }
	bool is_empty() const { return size == 0; }
	uint64_t get_dropped() const { return dropped; }

	// Records one item, or refuses it and counts the refusal when the ring is full.
	bool record(const T &p_item) {
		if (size >= ring.size()) {
			dropped++;
			return false;
		}
		ring[head] = p_item;
		head = (head + 1) % ring.size();
		size++;
		return true;
	}

	// Takes up to p_budget recorded items, oldest first; a negative budget takes none.
	LocalVector<T> submit(int64_t p_budget) {
		LocalVector<T> out;
		const uint32_t n = p_budget <= 0 ? 0 : (uint32_t)MIN((uint64_t)p_budget, (uint64_t)size);
		out.reserve(n);
		for (uint32_t i = 0; i < n; i++) {
			out.push_back(ring[tail]);
			ring[tail] = T(); // Release what the slot held.
			tail = (tail + 1) % ring.size();
			size--;
		}
		return out;
	}
};
