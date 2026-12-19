/*
 * VibeHost.cpp – the VIBE FM firmware host for VCV Rack.
 * Port of the VIBE FM SDK emulator's audio-worklet host (emulator/js/worklet.js).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "VibeHost.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <map>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#else
#include <direct.h>
#endif

#include "miniz.h"

#ifndef _WIN32
#define vibe_mkdir(p) mkdir((p), 0755)
#else
#define vibe_mkdir(p) _mkdir(p)
#endif

namespace vibe {

typedef unsigned int uint32;
typedef int int32;

// ---------------------------------------------------------------------------
// WAMR process-level init (once) + native imports ("env")
// ---------------------------------------------------------------------------

static bool gRuntimeInited = false;
static bool gNativesRegistered = false;

static void ensureRuntime() {
	if (gRuntimeInited)
		return;
	RuntimeInitArgs initArgs;
	memset(&initArgs, 0, sizeof(RuntimeInitArgs));
	initArgs.mem_alloc_type = Alloc_With_System_Allocator;
	wasm_runtime_full_init(&initArgs);
	gRuntimeInited = true;
}

static const char* kEnvModule = "env";

static inline uint32 f2u(float f) {
	uint32 u;
	memcpy(&u, &f, 4);
	return u;
}
static inline float u2f(uint32 u) {
	float f;
	memcpy(&f, &u, 4);
	return f;
}

static Host::Impl* gActive = nullptr;
static Host* gActiveHost = nullptr;

// --- small POSIX file helpers (C++11: no std::filesystem) -------------------

static void mkdirs(const std::string& path) {
	std::string cur;
	for (size_t i = 0; i <= path.size(); i++) {
		if (i == path.size() || path[i] == '/') {
			if (!cur.empty())
				vibe_mkdir(cur.c_str());
			if (i < path.size())
				cur += '/';
		}
		else {
			cur += path[i];
		}
	}
}

static bool fileExists(const std::string& path) {
	struct stat st;
	return stat(path.c_str(), &st) == 0;
}

static int64_t fileSize(const std::string& path) {
	struct stat st;
	if (stat(path.c_str(), &st) != 0)
		return -1;
	return (int64_t)st.st_size;
}

static int64_t fileMTime(const std::string& path) {
	struct stat st;
	if (stat(path.c_str(), &st) != 0)
		return 0;
	return (int64_t)st.st_mtime;
}

static bool isDirectory(const std::string& path) {
	struct stat st;
	return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool listDir(const std::string& path, std::vector<std::string>* out) {
	DIR* d = opendir(path.c_str());
	if (!d)
		return false;
	struct dirent* e;
	while ((e = readdir(d)) != nullptr) {
		std::string n = e->d_name;
		if (n == "." || n == "..")
			continue;
		out->push_back(n);
	}
	closedir(d);
	return true;
}

static std::vector<uint8_t> readFile(const std::string& path, int64_t offset, int max) {
	std::vector<uint8_t> out;
	FILE* f = fopen(path.c_str(), "rb");
	if (!f)
		return out;
	if (offset > 0 && fseek(f, (long)offset, SEEK_SET) != 0) {
		fclose(f);
		return out;
	}
	if (max > 0) {
		out.resize(max);
		size_t got = fread(out.data(), 1, max, f);
		out.resize(got);
	}
	fclose(f);
	return out;
}

static bool writeFile(const std::string& path, const char* data, int len, bool append) {
	std::string dir;
	size_t slash = path.find_last_of('/');
	if (slash != std::string::npos) {
		dir = path.substr(0, slash);
		mkdirs(dir);
	}
	FILE* f = fopen(path.c_str(), append ? "ab" : "wb");
	if (!f)
		return false;
	if (len > 0)
		fwrite(data, 1, len, f);
	fclose(f);
	return true;
}

// ---------------------------------------------------------------------------

struct Host::Impl {
	wasm_module_t module = nullptr;
	wasm_module_inst_t inst = nullptr;
	wasm_exec_env_t execEnv = nullptr;
	std::vector<uint8_t> wasmBytes;
	std::string storeDir;
	std::string mediaDir;
	std::string fwName = "firmware";

	wasm_function_inst_t fSdkVersion = nullptr;
	wasm_function_inst_t fWasmInit = nullptr;
	wasm_function_inst_t fIo = nullptr;
	wasm_function_inst_t fRear = nullptr;
	wasm_function_inst_t fTime = nullptr;
	wasm_function_inst_t fTransport = nullptr;
	wasm_function_inst_t fEvent = nullptr;
	wasm_function_inst_t fAudio = nullptr;
	wasm_function_inst_t fDraw = nullptr;
	wasm_function_inst_t fLeds = nullptr;
	wasm_function_inst_t fLabels = nullptr;
	wasm_function_inst_t fLink = nullptr;
	wasm_function_inst_t fParamCount = nullptr;
	wasm_function_inst_t fParamInfo = nullptr;
	wasm_function_inst_t fParamValue = nullptr;
	wasm_function_inst_t fParamSet = nullptr;
	wasm_function_inst_t fParamChanged = nullptr;
	wasm_function_inst_t fMidiOut = nullptr;
	wasm_function_inst_t fSysexBuf = nullptr;
	wasm_function_inst_t fSysexIn = nullptr;
	wasm_function_inst_t fWorkersStop = nullptr;

	uint32 ioBuf = 0;
	uint32 rearBuf = 0;
	uint32 timeBuf = 0;
	uint32 transportBuf = 0;
	uint32 midiOutBuf = 0;

	bool mediaAsked = false;
	std::vector<std::pair<uint32, bool>> pendingWritten;   // handle, ok

	char paramId[256][48];
	char paramName[256][48];
	float paramMin[256], paramMax[256], paramDef[256];
	int paramCount = 0;
	std::map<uint32, std::string> mediaHandles;
	uint32 nextHandle = 1;

	float* io() {
		if (!ioBuf)
			return nullptr;
		return (float*)wasm_runtime_addr_app_to_native(inst, ioBuf);
	}
};

static std::string readWasmStr(uint32 p, uint32 n) {
	if (!gActive || !gActive->inst || !p || !n)
		return "";
	char* base = (char*)wasm_runtime_addr_app_to_native(gActive->inst, p);
	if (!base)
		return "";
	n = std::min<uint32>(n, 4096);
	uint32 real = 0;
	while (real < n && base[real])
		real++;
	return std::string(base, base + real);
}

static void hostLog(wasm_exec_env_t exec_env, uint32 p, uint32 n) {
	std::string s = readWasmStr(p, n);
	if (!s.empty())
		fprintf(stderr, "[VibeFM] %s\n", s.c_str());
}

static void hostRequest(wasm_exec_env_t exec_env, uint32 what) {
	if (!gActiveHost)
		return;
	if (what == kReqRestart)
		gActiveHost->requestRestart();
	else if (what == kReqFirmwareMenu)
		gActiveHost->requestMenu();
	// kReqAudioInput: Rack inputs are always available
}

static bool validStoreName(const char* n, int l) {
	if (!n || l <= 0 || l > 127)
		return false;
	int parts = 1, seg = 0;
	for (int i = 0; i < l; i++) {
		char c = n[i];
		if (c == '/') {
			if (!seg || ++parts > 5)
				return false;
			seg = 0;
			continue;
		}
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
			return false;
		if (!seg && c == '.')
			return false;
		if (++seg > 63)
			return false;
	}
	return seg > 0;
}

static bool validMediaPath(const char* n, int l, int* keyLen) {
	// "key/part...": key 1..47 of A-Z a-z 0-9 _ -; parts: 1..255 bytes, no control chars, no ".."
	if (!n || l <= 0 || l > 1023)
		return false;
	int k = 0;
	for (; k < l && n[k] != '/'; k++) {
		char c = n[k];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return false;
	}
	if (k < 1 || k > 47)
		return false;
	*keyLen = k;
	int i = k;
	while (i < l) {
		if (n[i] == '/')
			i++;
		int st = i;
		while (i < l && n[i] != '/') {
			unsigned char c = n[i];
			if (c < 0x20 || c == 0x7F || c == '\\')
				return false;
			i++;
		}
		int sl = i - st;
		if (sl < 1 || sl > 255)
			return false;
		if (sl == 1 && n[st] == '.')
			return false;
		if (sl == 2 && n[st] == '.' && n[st + 1] == '.')
			return false;
	}
	return true;
}

// "key/rest" -> the host-side path, or "" if the key is unknown
static std::string mediaPath(Host::Impl* impl, const char* name, int keyLen) {
	std::string n(name, name + keyLen);
	if (n != "rack")
		return "";
	if ((int)strlen(name) == keyLen)
		return impl->mediaDir;
	return impl->mediaDir + "/" + (name + keyLen + 1);
}

static int32 hostStore(wasm_exec_env_t exec_env, int32 op, int32 np, int32 nl, int32 dp, int32 len) {
	if (!gActive || !gActive->inst)
		return -1;
	Host::Impl* impl = gActive;
	char* mem = (char*)wasm_runtime_addr_app_to_native(impl->inst, 0);
	if (!mem)
		return -1;
	const char* name = np && nl > 0 ? mem + np : "";
	const char* data = dp ? mem + dp : nullptr;
	int32 cap = len > 0 ? len : 0;

	switch (op) {
	case 0: {   // store read
		if (!validStoreName(name, nl))
			return -1;
		std::string p = impl->storeDir + "/" + name;
		if (!fileExists(p))
			return -1;
		int64_t sz = fileSize(p);
		if (sz < 0)
			return -1;
		int want = std::min<int64_t>(cap, sz);
		if (want > 0) {
			std::vector<uint8_t> d = readFile(p, 0, want);
			memcpy(mem + dp, d.data(), d.size());
			return (int32)d.size();
		}
		return 0;
	}
	case 1: {   // store write
		if (!validStoreName(name, nl) || len < 0)
			return -1;
		return writeFile(impl->storeDir + "/" + name, data, len, false) ? 0 : -1;
	}
	case 2: {   // store size
		if (!validStoreName(name, nl))
			return -1;
		int64_t sz = fileSize(impl->storeDir + "/" + name);
		return sz >= 0 ? (int32)sz : -1;
	}
	case 3: {   // store delete
		if (!validStoreName(name, nl))
			return -1;
		std::string p = impl->storeDir + "/" + name;
		bool existed = fileExists(p);
		if (existed)
			remove(p.c_str());
		return existed ? 0 : -1;
	}
	case 4: {   // store list
		std::vector<std::string> names;
		listDir(impl->storeDir, &names);
		std::sort(names.begin(), names.end());
		std::string out;
		for (auto& n : names) {
			std::string line = n + "\n";
			if ((int)out.size() + (int)line.size() > cap)
				break;
			out += line;
		}
		if (!out.empty())
			memcpy(mem + dp, out.data(), out.size());
		return (int32)out.size();
	}
	case 5: {   // store read at offset (offset in the first 4 bytes of data)
		if (!validStoreName(name, nl) || len < 4)
			return -1;
		uint32 off;
		memcpy(&off, mem + dp, 4);
		std::string p = impl->storeDir + "/" + name;
		int64_t sz = fileSize(p);
		if (sz < 0 || (int64_t)off > sz)
			return -1;
		int want = std::min<int64_t>(len, sz - off);
		if (want > 0) {
			std::vector<uint8_t> d = readFile(p, off, want);
			memcpy(mem + dp, d.data(), d.size());
			return (int32)d.size();
		}
		return 0;
	}
	case 6: {   // media sources
		std::string out;
		if (!impl->mediaDir.empty())
			out = "rack\tw\tRack\n";
		if ((int)out.size() > cap)
			out.resize(std::max(0, cap));
		if (!out.empty())
			memcpy(mem + dp, out.data(), out.size());
		impl->mediaAsked = true;
		return (int32)out.size();
	}
	case 7: {   // media list dir: "d\t\tname\n" / "f\tsize\tname\n"
		int keyLen = 0;
		if (!validMediaPath(name, nl, &keyLen) || impl->mediaDir.empty() || len < 4 || nl <= keyLen)
			return -1;
		std::string p = mediaPath(impl, name, keyLen);
		if (p.empty() || !isDirectory(p))
			return -1;
		uint32 skip;
		memcpy(&skip, mem + dp, 4);
		std::vector<std::string> names;
		listDir(p, &names);
		std::sort(names.begin(), names.end());
		std::string out;
		int skipped = 0;
		for (auto& n : names) {
			if ((uint32)skipped++ < skip)
				continue;
			std::string full = p + "/" + n;
			std::string line;
			if (isDirectory(full))
				line = "d\t\t" + n + "\n";
			else
				line = "f\t" + std::to_string((uint64_t)fileSize(full)) + "\t" + n + "\n";
			if ((int)out.size() + (int)line.size() > cap - 4)
				break;
			out += line;
		}
		if (!out.empty())
			memcpy(mem + dp + 4, out.data(), std::min<size_t>(out.size(), cap - 4));
		return (int32)(out.size() + 4);
	}
	case 8: {   // media stat: type u64 (1 file, 2 dir), size u64, mtime i64
		int keyLen = 0;
		if (!validMediaPath(name, nl, &keyLen) || impl->mediaDir.empty() || len < 16)
			return -1;
		std::string p = mediaPath(impl, name, keyLen);
		if (p.empty() || !fileExists(p))
			return -1;
		if (isDirectory(p)) {
			memset(mem + dp, 0, 16);
			((uint32*)(mem + dp))[0] = 2;
			return 2;
		}
		uint64_t* q = (uint64_t*)(mem + dp);
		q[0] = 1;
		q[1] = (uint64_t)fileSize(p);
		q[2] = (uint64_t)fileMTime(p);
		return 1;
	}
	case 9: {   // media read (64 KB blocks)
		int keyLen = 0;
		if (!validMediaPath(name, nl, &keyLen) || impl->mediaDir.empty() || len < 8)
			return -1;
		std::string p = mediaPath(impl, name, keyLen);
		if (p.empty())
			return -1;
		uint64_t off;
		memcpy(&off, mem + dp, 8);
		std::vector<uint8_t> d = readFile(p, off, len);
		if (d.empty())
			return 0;
		memcpy(mem + dp, d.data(), d.size());
		return (int32)d.size();
	}
	case 10: {  // media create for write
		if (!nl || nl > 200 || len < 2 || impl->mediaDir.empty())
			return -1;
		std::string fn(name, name + nl);
		for (char c : fn)
			if ((unsigned char)c < 0x20 || c == '\\' || c == '/')
				return -1;
		if (fn[0] == '.')
			return -1;
		std::string rel = "rack/VIBE FM/" + impl->fwName + "/" + fn;
		std::string p = impl->mediaDir + "/VIBE FM/" + impl->fwName + "/" + fn;
		if (!writeFile(p, nullptr, 0, false))
			return -1;
		if ((int)rel.size() + 1 > len)
			return -1;
		memcpy(mem + dp, rel.c_str(), rel.size() + 1);
		uint32 h = impl->nextHandle++;
		impl->mediaHandles[h] = p;
		return (int32)h;
	}
	case 11: {  // media append
		if (len < 0 || !impl->mediaHandles.count((uint32)nl))
			return -1;
		if (!writeFile(impl->mediaHandles[(uint32)nl], data, len, true))
			return -1;
		return 0;
	}
	case 12: {  // media close (keep = len != 0)
		auto it = impl->mediaHandles.find((uint32)nl);
		if (it == impl->mediaHandles.end())
			return -1;
		std::string p = it->second;
		impl->mediaHandles.erase(it);
		if (!len)
			remove(p.c_str());
		impl->pendingWritten.push_back(std::make_pair((uint32)nl, len != 0));
		return 0;
	}
	case 14: {  // device info (52 bytes, Protokoll 15b)
		if (len < 52)
			return -1;
		uint8_t* b = (uint8_t*)(mem + dp);
		memset(b, 0, 52);
		b[0] = 25;  // keys
		b[1] = 16;  // pads
		b[2] = 0;   // encoders_extra
		b[3] = 0;   // faders
		b[4] = 0;   // buttons_extra
		b[5] = 1;   // touch
		b[6] = 4;   // pad_cols
		b[7] = 4;   // pad_rows
		uint16_t* w = (uint16_t*)(mem + dp + 16);
		w[0] = kDisplayW;
		w[1] = kDisplayH;
		const char* n = "VIBE FM Rack";
		memcpy(mem + dp + 20, n, strlen(n));
		return 1;
	}
	case 15:
		return -1;  // no folder dialog from the audio thread (SDK 22)
	case 16:
		return -1;  // no host KEY/SCALE (SDK 28): firmware falls back to C major
	case 17:
	case 18:
		return 0;   // vibe_play_keys / vibe_scale_set: accepted, no-op
	default:
		return -1;
	}
}

static NativeSymbol gNatives[] = {
	{(char*)"vibe_host_log", (void*)hostLog, "(ii)", NULL},
	{(char*)"vibe_host_request", (void*)hostRequest, "(i)", NULL},
	{(char*)"vibe_host_store", (void*)hostStore, "(iiiii)i", NULL},
};

// ---------------------------------------------------------------------------
// Host
// ---------------------------------------------------------------------------

Host::Host() : impl(new Impl) {
	ensureRuntime();
	if (!gNativesRegistered) {
		wasm_runtime_register_natives(kEnvModule, gNatives, 3);
		gNativesRegistered = true;
	}
}

Host::~Host() {
	unload();
}

static bool extractWasmFromZip(const std::vector<uint8_t>& bytes, std::vector<uint8_t>* out, std::string* error) {
	mz_zip_archive zip;
	memset(&zip, 0, sizeof zip);
	if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) {
		if (error) *error = "not a valid .zip firmware package";
		return false;
	}
	bool found = false;
	int n = (int)mz_zip_reader_get_num_files(&zip);
	for (int i = 0; i < n && !found; i++) {
		mz_zip_archive_file_stat st;
		if (!mz_zip_reader_file_stat(&zip, i, &st))
			continue;
		std::string fn = st.m_filename;
		if (fn.size() >= 5 && fn.compare(fn.size() - 5, 5, ".wasm") == 0) {
			size_t sz = 0;
			void* d = mz_zip_reader_extract_to_heap(&zip, i, &sz, 0);
			if (d && sz) {
				out->assign((uint8_t*)d, (uint8_t*)d + sz);
				found = true;
			}
			if (d)
				mz_free(d);
		}
	}
	mz_zip_reader_end(&zip);
	if (!found && error)
		*error = "no .wasm inside the .zip";
	return found;
}

bool Host::loadWasm(const std::string& path, std::string* error) {
	std::lock_guard<std::recursive_mutex> lock(wasmMutex_);
	unload();
	ensureRuntime();
	if (!gNativesRegistered) {
		wasm_runtime_register_natives(kEnvModule, gNatives, 3);
		gNativesRegistered = true;
	}

	FILE* f = fopen(path.c_str(), "rb");
	if (!f) {
		if (error) *error = "cannot open " + path;
		return false;
	}
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	std::vector<uint8_t> bytes(sz);
	size_t got = fread(bytes.data(), 1, sz, f);
	fclose(f);
	bytes.resize(got);

	if (bytes.size() >= 4 && bytes[0] == 'P' && bytes[1] == 'K') {
		if (!extractWasmFromZip(bytes, &bytes, error))
			return false;
	}
	if (bytes.size() < 8 || !(bytes[0] == 0 && bytes[1] == 'a' && bytes[2] == 's' && bytes[3] == 'm')) {
		if (error) *error = "not a WebAssembly file";
		return false;
	}

	impl->wasmBytes = bytes;
	char errBuf[256] = {0};
	impl->module = wasm_runtime_load(impl->wasmBytes.data(), impl->wasmBytes.size(), errBuf, sizeof errBuf);
	if (!impl->module) {
		if (error) *error = std::string("load: ") + errBuf;
		return false;
	}
	impl->inst = wasm_runtime_instantiate(impl->module, 64 * 1024, 256 * 1024 * 1024, errBuf, sizeof errBuf);
	if (!impl->inst) {
		if (error) *error = std::string("instantiate: ") + errBuf;
		return false;
	}
	impl->execEnv = wasm_runtime_create_exec_env(impl->inst, 512 * 1024);
	if (!impl->execEnv) {
		if (error) *error = "exec_env";
		return false;
	}

	auto lookup = [&](const char* n) { return wasm_runtime_lookup_function(impl->inst, n); };
	impl->fSdkVersion = lookup("vibe_sdk_version");
	impl->fWasmInit = lookup("vibe_wasm_init");
	impl->fIo = lookup("vibe_wasm_io");
	impl->fRear = lookup("vibe_wasm_rear");
	impl->fTime = lookup("vibe_wasm_time");
	impl->fTransport = lookup("vibe_wasm_transport");
	impl->fEvent = lookup("vibe_wasm_event");
	impl->fAudio = lookup("vibe_wasm_audio");
	impl->fDraw = lookup("vibe_wasm_draw");
	impl->fLeds = lookup("vibe_wasm_leds");
	impl->fLabels = lookup("vibe_wasm_labels");
	impl->fLink = lookup("vibe_wasm_link");
	impl->fParamCount = lookup("vibe_wasm_param_count");
	impl->fParamInfo = lookup("vibe_wasm_param_info");
	impl->fParamValue = lookup("vibe_wasm_param_value");
	impl->fParamSet = lookup("vibe_wasm_param_set");
	impl->fParamChanged = lookup("vibe_wasm_param_changed");
	impl->fMidiOut = lookup("vibe_wasm_midi_out");
	impl->fSysexBuf = lookup("vibe_wasm_sysex_buf");
	impl->fSysexIn = lookup("vibe_wasm_sysex_in");
	impl->fWorkersStop = lookup("vibe_wasm_workers_stop");

	gActive = impl.get();
	gActiveHost = this;

	if (impl->fIo)
		impl->ioBuf = callP(impl->fIo);
	if (!impl->ioBuf) {
		if (error) *error = "firmware has no vibe_wasm_io (not a VIBE FM firmware)";
		unload();
		return false;
	}
	if (impl->fRear)
		impl->rearBuf = callP(impl->fRear);
	if (impl->fTime)
		impl->timeBuf = callP(impl->fTime);
	if (impl->fTransport)
		impl->transportBuf = callP(impl->fTransport);
	if (impl->fMidiOut)
		impl->midiOutBuf = callP(impl->fMidiOut);

	sdk_ = callI(impl->fSdkVersion);
	if (sdk_ < 1)
		sdk_ = 1;

	float sr = sampleRate_;
	uint32 a[1] = {f2u(sr)};
	if (impl->fWasmInit)
		wasm_runtime_call_wasm(impl->execEnv, impl->fWasmInit, 1, a);

	// firmware id from the file name: the store/media sub-folder
	std::string stem = path;
	size_t slash = stem.find_last_of('/');
	if (slash != std::string::npos)
		stem = stem.substr(slash + 1);
	size_t dot = stem.find_last_of('.');
	if (dot != std::string::npos)
		stem = stem.substr(0, dot);
	for (auto& c : stem)
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
			c = '_';
	if (stem.empty())
		stem = "firmware";
	fwid_ = stem;
	impl->fwName = stem;

	// display name: the file's base name without its extension (Windows paths too)
	std::string disp = path;
	slash = disp.find_last_of("/\\");
	if (slash != std::string::npos)
		disp = disp.substr(slash + 1);
	dot = disp.find_last_of('.');
	if (dot != std::string::npos)
		disp = disp.substr(0, dot);
	if (disp.empty())
		disp = stem;
	fwDisplay_ = disp;

	readParams();
	ok_ = true;
	mediaSourcesSent_ = false;
	return true;
}

void Host::unload() {
	std::lock_guard<std::recursive_mutex> lock(wasmMutex_);
	if (impl->execEnv) {
		if (ok_ && impl->fWorkersStop) {
			uint32 a[1] = {0};
			wasm_runtime_call_wasm(impl->execEnv, impl->fWorkersStop, 1, a);
		}
		wasm_runtime_destroy_exec_env(impl->execEnv);
	}
	if (impl->inst)
		wasm_runtime_deinstantiate(impl->inst);
	if (impl->module)
		wasm_runtime_unload(impl->module);
	impl->execEnv = nullptr;
	impl->inst = nullptr;
	impl->module = nullptr;
	impl->ioBuf = 0;
	impl->rearBuf = 0;
	impl->mediaHandles.clear();
	if (gActive == impl.get()) {
		gActive = nullptr;
		gActiveHost = nullptr;
	}
	ok_ = false;
}

int32 Host::callI(wasm_function_inst_t f) {
	uint32 a[8] = {0};
	if (!f || !wasm_runtime_call_wasm(impl->execEnv, f, 0, a))
		return 0;
	return (int32)a[0];
}

uint32 Host::callP(wasm_function_inst_t f) {
	return (uint32)callI(f);
}

void Host::readParams() {
	impl->paramCount = 0;
	if (!impl->fParamCount || !impl->fParamInfo || !impl->inst)
		return;
	int n = callI(impl->fParamCount);
	char* mem = (char*)wasm_runtime_addr_app_to_native(impl->inst, 0);
	if (!mem)
		return;
	n = std::min(n, 256);
	for (int i = 0; i < n; i++) {
		uint32 a[1] = {(uint32)i};
		if (!wasm_runtime_call_wasm(impl->execEnv, impl->fParamInfo, 1, a) || !a[0])
			continue;
		uint8_t* q = (uint8_t*)(mem + a[0]);
		auto rd32 = [&](int o) { uint32 v; memcpy(&v, q + o, 4); return v; };
		auto rdF = [&](int o) { float v; memcpy(&v, q + o, 4); return v; };
		impl->paramMin[i] = rdF(8);
		impl->paramMax[i] = rdF(12);
		impl->paramDef[i] = rdF(16);
		auto cstr = [&](uint32 p, int max) -> std::string {
			if (!p)
				return "";
			char* s = mem + p;
			int l = 0;
			while (l < max && s[l])
				l++;
			return std::string(s, s + l);
		};
		std::string id = cstr(rd32(0), 40);
		std::string nm = cstr(rd32(4), 40);
		snprintf(impl->paramId[i], 48, "%s", id.c_str());
		snprintf(impl->paramName[i], 48, "%s", nm.c_str());
		impl->paramCount = i + 1;
	}
}

// --- events

void Host::pushEvent(const Event& e) {
	int w = ringW_.load(std::memory_order_relaxed);
	int r = ringR_.load(std::memory_order_acquire);
	int next = (w + 1) % kEventRingSize;
	if (next == r)
		return;
	ring_[w] = e;
	ringW_.store(next, std::memory_order_release);
}

void Host::touchDown(int x, int y) {
	pushEvent({kEventTouch, 0, 1, {0, 0, 0}, (float)(y * 512 + x)});
}
void Host::touchMove(int x, int y) {
	pushEvent({kEventTouch, 1, 1, {0, 0, 0}, (float)(y * 512 + x)});
}
void Host::touchUp(int x, int y) {
	pushEvent({kEventTouch, 2, 0, {0, 0, 0}, (float)(y * 512 + x)});
}

void Host::midiIn(const uint8_t* bytes, int len) {
	if (len < 1 || len > 3)
		return;
	Event e;
	e.type = kEventMidi;
	e.id = 0;
	e.down = 1;
	e.midi[0] = bytes[0];
	e.midi[1] = len > 1 ? bytes[1] : 0;
	e.midi[2] = len > 2 ? bytes[2] : 0;
	e.value = 0.f;
	pushEvent(e);
}

void Host::sysexIn(const uint8_t* bytes, int len) {
	if (!ok_ || !impl->fSysexBuf || !impl->fSysexIn || len < 2 || len > 4096 || bytes[0] != 0xF0)
		return;
	uint32 r[1] = {0};
	if (!wasm_runtime_call_wasm(impl->execEnv, impl->fSysexBuf, 0, r) || !r[0])
		return;
	uint8_t* dst = (uint8_t*)wasm_runtime_addr_app_to_native(impl->inst, r[0]);
	if (!dst)
		return;
	memcpy(dst, bytes, len);
	uint32 b[1] = {(uint32)len};
	wasm_runtime_call_wasm(impl->execEnv, impl->fSysexIn, 1, b);
}

void Host::transportPlay(bool playing) {
	if (playing_ == playing)
		return;
	playing_ = playing;
	if (playing)
		beat_ = 0.0;
	pushEvent({kEventTransport, kTransportPlay, (uint8_t)(playing ? 1 : 0), {0, 0, 0}, 0.f});
}

void Host::transportTempo(float bpm) {
	if (bpm == transportBpm_)
		return;
	transportBpm_ = bpm;
	pushEvent({kEventTransport, kTransportTempo, 0, {0, 0, 0}, bpm});
}

// --- audio thread

void Host::processBlock(const float* inL, const float* inR, float* outL, float* outR, int frames) {
	std::lock_guard<std::recursive_mutex> lock(wasmMutex_);
	if (!ok_ || !impl->ioBuf)
		return;

	// 1. queued events from the UI
	{
		int r = ringR_.load(std::memory_order_relaxed);
		int w = ringW_.load(std::memory_order_acquire);
		while (r != w) {
			fireEvent(ring_[r]);
			r = (r + 1) % kEventRingSize;
		}
		ringR_.store(r, std::memory_order_release);
	}

	// 2. audio (in | outL | outR | in2, 256 floats each)
	int n = std::min(frames, 256);
	float* io = impl->io();
	if (!io)
		return;
	// rear panel CV in (vibe_rear: cv_out @0, gate_out @4, cv_in @8)
	if (impl->rearBuf) {
		float* rear = (float*)wasm_runtime_addr_app_to_native(impl->inst, impl->rearBuf);
		if (rear)
			rear[2] = cvIn_.load(std::memory_order_relaxed);
	}
	int hasInput = 0;
	if (inL) {
		for (int i = 0; i < n; i++)
			io[i] = inL[i] / 5.f;
		hasInput |= 1;
	}
	if (inR) {
		for (int i = 0; i < n; i++)
			io[768 + i] = inR[i] / 5.f;
		hasInput |= 2;
	}
	fillTransport();
	uint32 a[2] = {(uint32)n, (uint32)hasInput};
	if (!wasm_runtime_call_wasm(impl->execEnv, impl->fAudio, 2, a)) {
		ok_ = false;
		return;
	}
	for (int i = 0; i < n; i++) {
		outL[i] = io[256 + i] * 5.f;
		outR[i] = io[512 + i] * 5.f;
	}
	beat_ += (double)n * transportBpm_ / 60.0 / (double)sampleRate_;
	frameCount_ += n;

	// 3. draw flow (~30 fps)
	if (lastDrawFrame_ < 0 || frameCount_ - lastDrawFrame_ >= kDrawIntervalFrames) {
		lastDrawFrame_ = frameCount_;
		drawSnapshot();
	}

	// 4. MIDI out
	drainMidiInternal();
}

void Host::fireEvent(const Event& e) {
	if (!ok_ || !impl->fEvent)
		return;
	uint32 midi = (uint32)e.midi[0] | ((uint32)e.midi[1] << 8) | ((uint32)e.midi[2] << 16);
	uint32 a[5] = {e.type, e.id, e.down, f2u(e.value), midi};
	wasm_runtime_call_wasm(impl->execEnv, impl->fEvent, 5, a);
}

void Host::fillTransport() {
	if (!impl->transportBuf || !impl->inst)
		return;
	uint8_t* t = (uint8_t*)wasm_runtime_addr_app_to_native(impl->inst, impl->transportBuf);
	if (!t)
		return;
	int32_t has = playing_ ? 1 : 0;
	int32_t playing = has;
	float bpm = transportBpm_;
	double b = beat_;
	double bar = std::floor(b / 4.0) * 4.0;
	int32_t sig = 4, loop = 0;
	memcpy(t + 0, &has, 4);
	memcpy(t + 4, &playing, 4);
	memcpy(t + 8, &bpm, 4);
	memcpy(t + 12, &sig, 4);
	memcpy(t + 16, &sig, 4);
	memcpy(t + 24, &b, 8);
	memcpy(t + 32, &bar, 8);
	memcpy(t + 40, &loop, 4);
}

void Host::drawSnapshot() {
	if (!impl->fDraw || !impl->fLeds || !impl->inst)
		return;
	uint32 fb = callP(impl->fDraw);
	if (!fb)
		return;
	uint16_t* fbm = (uint16_t*)wasm_runtime_addr_app_to_native(impl->inst, fb);
	if (!fbm)
		return;
	Frame f;
	memset(f.linkPage, 0, sizeof f.linkPage);
	memset(f.linkName, 0, sizeof f.linkName);
	memset(f.linkValue, 0, sizeof f.linkValue);
	memcpy(f.fb, fbm, kDisplayW * kDisplayH * 2);
	uint32 leds = callP(impl->fLeds);
	if (leds) {
		uint8_t* lm = (uint8_t*)wasm_runtime_addr_app_to_native(impl->inst, leds);
		if (lm)
			memcpy(f.leds, lm, 384);
	}
	if (impl->fLabels) {
		uint32 lb = callP(impl->fLabels);
		if (lb) {
			uint8_t* lbp = (uint8_t*)wasm_runtime_addr_app_to_native(impl->inst, lb);
			if (lbp)
				memcpy(f.labels, lbp, kBtnCount * 8);
		}
	}
	// SDK 24 Link: serial @0, page[20] @4, name[7][12] @24, value[7][12] @108
	if (impl->fLink) {
		uint32 lk = callP(impl->fLink);
		if (lk) {
			uint8_t* lkp = (uint8_t*)wasm_runtime_addr_app_to_native(impl->inst, lk);
			if (lkp)
				memcpy(f.linkPage, lkp + 4, 20 + kEncCount * 12 + kEncCount * 12);
		}
	}
	f.valid = true;
	f.seq = ++frameSeq_;
	{
		std::lock_guard<std::mutex> lock(frameMutex_);
		frame_ = f;
		frameValid_ = true;
	}
}

bool Host::copyFrame(Frame* out) {
	std::lock_guard<std::mutex> lock(frameMutex_);
	if (!frameValid_)
		return false;
	*out = frame_;
	return true;
}

// --- MIDI out queue (Protokoll 7.4): w @0, r @4, entries @16, 6 bytes, 256 slots

void Host::drainMidiInternal() {
	if (!impl->midiOutBuf || !impl->inst)
		return;
	uint8_t* m = (uint8_t*)wasm_runtime_addr_app_to_native(impl->inst, impl->midiOutBuf);
	if (!m)
		return;
	uint32 w, r;
	memcpy(&w, m + 0, 4);
	memcpy(&r, m + 4, 4);
	if (r != w) {
		for (; r != w; r++) {
			uint8_t* q = m + 16 + (r % 256) * 6;
			uint8_t st = q[2], len = q[5];
			if (!len && st == 0xF0) {
				uint32 n;
				memcpy(&n, m + 12, 4);
				if (n >= 2 && n <= 256) {
					for (uint32 i = 0; i < n; i++)
						midiOutQueue_.push(*(m + 1552 + i));
				}
				uint32 zero = 0;
				memcpy(m + 12, &zero, 4);
				continue;
			}
			if (len < 1 || len > 3 || st < 0x80)
				continue;
			midiOutQueue_.push(st);
			if (len >= 2)
				midiOutQueue_.push(q[3]);
			if (len >= 3)
				midiOutQueue_.push(q[4]);
		}
		memcpy(m + 4, &r, 4);
	}
	flushMediaEvents();
}

void Host::flushMediaEvents() {
	if (!impl->pendingWritten.empty()) {
		auto pw = impl->pendingWritten;
		impl->pendingWritten.clear();
		for (auto& p : pw) {
			fireEvent({kEventMedia, kMediaEvWritten, (uint8_t)(p.second ? 1 : 0), {0, 0, 0}, (float)p.first});
		}
	}
	if (impl->mediaAsked && !mediaSourcesSent_) {
		mediaSourcesSent_ = true;
		int n = impl->mediaDir.empty() ? 0 : 1;
		fireEvent({kEventMedia, kMediaEvSources, (uint8_t)(n ? 1 : 0), {0, 0, 0}, (float)n});
	}
}

std::vector<uint8_t> Host::drainMidiOut() {
	std::vector<uint8_t> out;
	while (!midiOutQueue_.empty())
		out.push_back(midiOutQueue_.shift());
	return out;
}

// --- rear panel + reinit

bool Host::readRear(float* cvOut, float* gateOut) {
	if (!impl->rearBuf || !impl->inst)
		return false;
	float* rear = (float*)wasm_runtime_addr_app_to_native(impl->inst, impl->rearBuf);
	if (!rear)
		return false;
	if (cvOut) *cvOut = rear[0];
	if (gateOut) *gateOut = rear[1];
	return true;
}

void Host::setCvIn(float volts) {
	if (volts < -5.f)
		volts = -5.f;
	if (volts > 5.f)
		volts = 5.f;
	cvIn_.store(volts, std::memory_order_relaxed);
}

void Host::reinit(float sampleRate) {
	sampleRate_ = sampleRate;
	std::lock_guard<std::recursive_mutex> lock(wasmMutex_);
	if (!ok_ || !impl->fWasmInit)
		return;
	uint32 a[1] = {f2u(sampleRate)};
	wasm_runtime_call_wasm(impl->execEnv, impl->fWasmInit, 1, a);
	beat_ = 0.0;
}

// --- persistence

void Host::setStoreDir(const std::string& dir) {
	storeDir_ = dir;
	impl->storeDir = dir;
	mkdirs(dir);
}

void Host::mediaSetFolder(const std::string& folder) {
	mediaDir_ = folder;
	impl->mediaDir = folder;
}

void Host::sendSaveEvent() {
	pushEvent({kEventSave, 0, 1, {0, 0, 0}, 0.f});
}

void Host::requestRestart() {
	wantRestart_.store(true, std::memory_order_release);
}
void Host::requestMenu() {
	wantMenu_.store(true, std::memory_order_release);
}

// --- params

int Host::paramCount() {
	return impl->paramCount;
}
std::string Host::paramId(int i) {
	return i >= 0 && i < 256 ? std::string(impl->paramId[i]) : "";
}
std::string Host::paramName(int i) {
	return i >= 0 && i < 256 ? std::string(impl->paramName[i]) : "";
}
float Host::paramMin(int i) {
	return i >= 0 && i < 256 ? impl->paramMin[i] : 0.f;
}
float Host::paramMax(int i) {
	return i >= 0 && i < 256 ? impl->paramMax[i] : 1.f;
}
float Host::paramDefault(int i) {
	return i >= 0 && i < 256 ? impl->paramDef[i] : 0.f;
}
float Host::paramValue(int i) {
	if (!ok_ || !impl->fParamValue || i < 0)
		return 0.f;
	uint32 a[1] = {(uint32)i};
	if (!wasm_runtime_call_wasm(impl->execEnv, impl->fParamValue, 1, a))
		return 0.f;
	return u2f(a[0]);
}
void Host::paramSet(int i, float v) {
	if (!ok_ || !impl->fParamSet || i < 0)
		return;
	uint32 a[2] = {(uint32)i, f2u(v)};
	wasm_runtime_call_wasm(impl->execEnv, impl->fParamSet, 2, a);
}

} // namespace vibe
