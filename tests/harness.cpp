/*
 * Standalone harness: loads a VIBE FM firmware .wasm with WAMR (same build
 * config as the Rack plugin) and drives the ABI end to end.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <map>

#include "wasm_export.h"

static const int kDisplayW = 480, kDisplayH = 320;

static std::map<std::string, std::vector<uint8_t>> gStore;

static void host_log(wasm_exec_env_t env, uint64_t p, uint32_t n) {
	wasm_module_inst_t inst = wasm_runtime_get_module_inst(env);
	char buf[512];
	uint32_t m = n < sizeof(buf) - 1 ? n : sizeof(buf) - 1;
	if (!wasm_runtime_validate_app_addr(inst, p, n)) return;
	memcpy(buf, wasm_runtime_addr_app_to_native(inst, p), m);
	buf[m] = 0;
	printf("[fw] %s\n", buf);
}

static void host_request(wasm_exec_env_t, uint32_t what) {
	printf("[fw] request(%u)\n", what);
}

static uint32_t host_store(wasm_exec_env_t env, uint32_t op, uint64_t np, uint32_t nl, uint64_t dp, uint32_t len) {
	wasm_module_inst_t inst = wasm_runtime_get_module_inst(env);
	char name[256];
	if (nl > 255 || !wasm_runtime_validate_app_addr(inst, np, nl)) return 0xFFFFFFFFu;
	memcpy(name, wasm_runtime_addr_app_to_native(inst, np), nl);
	name[nl] = 0;
	printf("[fw] store op=%u name=%s len=%u\n", op, name, len);
	auto it = gStore.find(name);
	switch (op) {
		case 0: case 5: {
			if (it == gStore.end()) return 0;
			uint32_t n = (uint32_t)it->second.size();
			if (len) {
				if (op == 5) {
					uint64_t off = 0;
					memcpy(&off, wasm_runtime_addr_app_to_native(inst, dp), 8);
					if (off < n) {
						uint32_t m = len < n - (uint32_t)off ? len : n - (uint32_t)off;
						memcpy(wasm_runtime_addr_app_to_native(inst, dp), it->second.data() + off, m);
					}
				} else if (wasm_runtime_validate_app_addr(inst, dp, len)) {
					uint32_t m = len < n ? len : n;
					memcpy(wasm_runtime_addr_app_to_native(inst, dp), it->second.data(), m);
				}
			}
			return n;
		}
		case 1: {
			std::vector<uint8_t> v(len);
			if (len && wasm_runtime_validate_app_addr(inst, dp, len))
				memcpy(v.data(), wasm_runtime_addr_app_to_native(inst, dp), len);
			gStore[name] = v;
			return 1;
		}
		case 2: return it == gStore.end() ? 0 : (uint32_t)it->second.size();
		case 3: gStore.erase(name); return 1;
		default: return 0;
	}
}

static NativeSymbol gNatives[] = {
	{(char*)"vibe_host_log", (void*)host_log, (char*)"(ii)", nullptr},
	{(char*)"vibe_host_request", (void*)host_request, (char*)"(i)", nullptr},
	{(char*)"vibe_host_store", (void*)host_store, (char*)"(iiiii)i", nullptr},
};

static std::vector<char> readFile(const char* path) {
	FILE* f = fopen(path, "rb");
	if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	std::vector<char> v(n);
	if (fread(v.data(), 1, n, f) != (size_t)n) { fprintf(stderr, "short read\n"); exit(1); }
	fclose(f);
	return v;
}

struct Ctx {
	wasm_module_t mod = nullptr;
	wasm_module_inst_t inst = nullptr;
	wasm_exec_env_t env = nullptr;

	bool call(const char* name, uint32_t* argv, uint32_t argc) {
		wasm_function_inst_t fn = wasm_runtime_lookup_function(inst, name);
		if (!fn) { fprintf(stderr, "missing export %s\n", name); return false; }
		if (!wasm_runtime_call_wasm(env, fn, argc, (unsigned int*)argv)) {
			fprintf(stderr, "call %s failed: %s\n", name, wasm_runtime_get_exception(inst));
			return false;
		}
		return true;
	}
};

int main(int argc, char** argv) {
	if (argc < 2) { fprintf(stderr, "usage: %s firmware.wasm\n", argv[0]); return 1; }
	auto img = readFile(argv[1]);

	RuntimeInitArgs args;
	memset(&args, 0, sizeof(args));
	args.mem_alloc_type = Alloc_With_System_Allocator;
	if (!wasm_runtime_full_init(&args)) { fprintf(stderr, "full_init failed\n"); return 1; }
	if (!wasm_runtime_register_natives("env", gNatives, 3)) { fprintf(stderr, "register_natives failed\n"); return 1; }

	char err[256] = {0};
	Ctx c;
	c.mod = wasm_runtime_load((uint8_t*)img.data(), img.size(), err, sizeof(err));
	if (!c.mod) { fprintf(stderr, "load failed: %s\n", err); return 1; }
	printf("load OK (%zu bytes)\n", img.size());
	c.inst = wasm_runtime_instantiate(c.mod, 64 * 1024, 16 * 1024 * 1024, err, sizeof(err));
	if (!c.inst) { fprintf(stderr, "instantiate failed: %s\n", err); return 1; }
	c.env = wasm_runtime_get_exec_env_singleton(c.inst);
	if (!c.env) { fprintf(stderr, "exec_env failed\n"); return 1; }

	const char* expts[] = {"vibe_wasm_init", "vibe_wasm_io", "vibe_wasm_rear", "vibe_wasm_time",
		"vibe_wasm_transport", "vibe_wasm_event", "vibe_wasm_audio", "vibe_wasm_draw",
		"vibe_wasm_leds", "vibe_wasm_param_count", "vibe_wasm_param_info", "vibe_wasm_param_value",
		"vibe_wasm_param_set", "vibe_wasm_midi_out", "vibe_wasm_labels", "vibe_wasm_sysex_in"};
	for (const char* e : expts)
		printf("  export %-24s %s\n", e, wasm_runtime_lookup_function(c.inst, e) ? "yes" : "MISSING");

	uint32_t v[8];

	// sample rate init
	float sr = 48000.f;
	memcpy(v, &sr, 4);
	if (!c.call("vibe_wasm_init", v, 1)) return 1;

	// audio block: 256 frames per half, no input
	v[0] = 256;
	v[1] = 0;
	if (!c.call("vibe_wasm_audio", v, 2)) return 1;

	// read io buffer (in|outL|outR|in2, 256 floats each)
	if (!c.call("vibe_wasm_io", v, 0)) return 1;
	float* io = (float*)wasm_runtime_addr_app_to_native(c.inst, v[0]);
	float peak = 0.f;
	for (int i = 0; i < 256; i++)
		peak = std::max(peak, std::fabs(io[256 + i]));
	printf("audio block OK, outL peak %.6f\n", peak);

	// a UI event: encoder 0 turn, value +1
	float one = 1.f;
	v[0] = 4; v[1] = 0; v[2] = 0; v[3] = 0;
	memcpy(&v[4], &one, 4);
	v[5] = 0;
	if (!c.call("vibe_wasm_event", v, 6)) return 1;

	// draw
	if (!c.call("vibe_wasm_draw", v, 0)) return 1;
	uint16_t* fb = (uint16_t*)wasm_runtime_addr_app_to_native(c.inst, v[0]);
	uint32_t nonzero = 0;
	for (int i = 0; i < kDisplayW * kDisplayH; i++)
		if (fb[i]) nonzero++;
	printf("draw OK, %u/%d nonzero pixels\n", nonzero, kDisplayW * kDisplayH);

	// param count
	if (c.call("vibe_wasm_param_count", v, 0))
		printf("params: %u\n", v[0]);

	// leds
	if (c.call("vibe_wasm_leds", v, 0))
		printf("leds OK at offset %u\n", v[0]);

	wasm_runtime_deinstantiate(c.inst);
	wasm_runtime_unload(c.mod);
	wasm_runtime_destroy();
	printf("ALL OK\n");
	return 0;
}
