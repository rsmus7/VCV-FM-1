/*
 * VibeHost – runs one VIBE FM firmware (.wasm) inside VCV Rack.
 *
 * The firmware ABI is the VIBE FM SDK (https://github.com/Vibe-FM-SDK/vibe-fm-sdk, Apache-2.0):
 * the firmware imports vibe_host_log / vibe_host_request / vibe_host_store and exports
 * vibe_on_* callbacks driven through vibe_wasm_* helper exports, all over shared memory.
 * This is a port of the SDK emulator's audio-worklet host (emulator/js/worklet.js).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "rack.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "wasm_export.h"

namespace vibe {

typedef unsigned int uint32;
typedef int int32;

constexpr int kDisplayW = 480;
constexpr int kDisplayH = 320;

constexpr int kEventPad = 1;
constexpr int kEventKey = 2;
constexpr int kEventButton = 3;
constexpr int kEventEncoder = 4;
constexpr int kEventMidi = 5;
constexpr int kEventPedal = 6;
constexpr int kEventClock = 7;
constexpr int kEventTransport = 8;
constexpr int kEventNote = 9;
constexpr int kEventMedia = 12;
constexpr int kEventSysex = 14;
constexpr int kEventTouch = 16;
constexpr int kEventSave = 18;

constexpr int kBtnF1 = 0;
constexpr int kBtnF2 = 1;
constexpr int kBtnF3 = 2;
constexpr int kBtnF4 = 3;
constexpr int kBtnF5 = 4;
constexpr int kBtnF6 = 5;
constexpr int kBtnShift = 6;
constexpr int kBtnOctDown = 7;
constexpr int kBtnOctUp = 8;
constexpr int kBtnEnter = 9;
constexpr int kBtnK1 = 10;
constexpr int kBtnK2 = 11;
constexpr int kBtnK3 = 12;
constexpr int kBtnK4 = 13;
constexpr int kBtnK5 = 14;
constexpr int kBtnK6 = 15;
constexpr int kBtnReturn = 16;
constexpr int kBtnHome = 17;
constexpr int kBtnLeft = 18;
constexpr int kBtnMenu = 19;
constexpr int kBtnRight = 20;
constexpr int kBtnRec = 21;
constexpr int kBtnStop = 22;
constexpr int kBtnPlay = 23;
constexpr int kBtnDataPush = 24;
constexpr int kBtnCount = 25;
constexpr int kBtnX1 = 64;   // encoder push buttons: X1..X4 = E1..E4, X5 = A, X6 = B

constexpr int kEncE1 = 0;   // .. E4 = 3, A = 4, B = 5, DATA = 6
constexpr int kEncCount = 7;

constexpr int kReqFirmwareMenu = 1;
constexpr int kReqAudioInput = 2;
constexpr int kReqRestart = 3;

constexpr int kTransportPlay = 0;
constexpr int kTransportTempo = 1;

constexpr int kMediaEvSources = 0;
constexpr int kMediaEvWritten = 1;
constexpr int kMediaEvReady = 2;

// One queued control event (SPSC: UI thread -> audio thread).
struct Event {
	uint8_t type;
	uint8_t id;
	uint8_t down;
	uint8_t midi[3];
	float value;
};

// A draw snapshot for the UI thread.
struct Frame {
	uint16_t fb[kDisplayW * kDisplayH];
	uint8_t leds[384];   // pad_rgb[16] pad_lvl[16] btn_rgb[25] btn_lvl[25] ring[7] ring_bipolar[7]
	uint8_t labels[kBtnCount][8];
	char linkPage[20];   // SDK 24 Link: what the page and the encoders are now
	char linkName[kEncCount][12];
	char linkValue[kEncCount][12];
	uint32_t seq = 0;    // bumped with every new snapshot
	bool valid = false;
};

class Host {
public:
	struct Impl;
	Host();
	~Host();

	bool loadWasm(const std::string& path, std::string* error);
	void unload();

	bool ok() const { return ok_; }
	int sdkVersion() const { return sdk_; }
	const std::string& firmwareId() const { return fwid_; }
	const std::string& firmwareName() const { return fwDisplay_; }   // base name without path/extension, for display

	// --- UI thread: queue an event; processed between audio blocks.
	void pushEvent(const Event& e);
	void touchDown(int x, int y);
	void touchMove(int x, int y);
	void touchUp(int x, int y);

	// --- audio thread
	void processBlock(const float* inL, const float* inR, float* outL, float* outR, int frames);
	void midiIn(const uint8_t* bytes, int len);
	void sysexIn(const uint8_t* bytes, int len);
	void transportPlay(bool playing);
	void transportTempo(float bpm);
	bool playing() const { return playing_; }

	std::vector<uint8_t> drainMidiOut();

	// rear panel (SDK 2): firmware's CV/gate out; returns false if absent
	bool readRear(float* cvOut, float* gateOut);

	// rear panel CV in (SDK 2): -5..+5 V, 1 V/oct; the firmware reads it with vibe_cv_in()
	void setCvIn(float volts);

	// re-run vibe_wasm_init after a sample-rate change
	void reinit(float sampleRate);

	// set the sample rate used by the next loadWasm/reinit
	void setSampleRate(float sr) { sampleRate_ = sr; }

	// --- draw snapshot (written on the audio thread, read by the UI)
	bool copyFrame(Frame* out);

	// --- persistence
	std::string storeDir() const { return storeDir_; }
	void setStoreDir(const std::string& dir);
	void mediaSetFolder(const std::string& folder);
	std::string mediaFolder() const { return mediaDir_; }
	void sendSaveEvent();

	// --- host requests the firmware made (polled by the module)
	void requestRestart();
	void requestMenu();
	bool wantsMenu() { return wantMenu_.exchange(false); }
	bool wantsRestart() { return wantRestart_.exchange(false); }

	// --- firmware params (Editor, SDK 8+)
	int paramCount();
	std::string paramId(int i);
	std::string paramName(int i);
	float paramMin(int i);
	float paramMax(int i);
	float paramDefault(int i);
	float paramValue(int i);
	void paramSet(int i, float v);

	// firmware's sample-rate-free time base (draw pacing)
	static constexpr int kDrawIntervalFrames = 1440;   // ~30 ms at 48 kHz

private:
	std::unique_ptr<Impl> impl;

	// serializes wasm access between the audio thread and firmware (re)load
	std::recursive_mutex wasmMutex_;
	float sampleRate_ = 44100.f;

	bool ok_ = false;
	int sdk_ = 0;
	std::string fwid_;
	std::string fwDisplay_;
	std::string storeDir_;
	std::string mediaDir_;
	bool playing_ = false;
	std::atomic<float> cvIn_{0.f};   // rear panel CV in, written by the module thread
	std::atomic<bool> wantMenu_{false};
	std::atomic<bool> wantRestart_{false};
	bool mediaSourcesSent_ = false;
	int64_t lastDrawFrame_ = -1000000;
	uint32_t frameSeq_ = 0;

	// lock-free SPSC ring for UI -> audio events
	static constexpr int kEventRingSize = 1024;
	Event ring_[kEventRingSize];
	std::atomic<int> ringW_{0};
	std::atomic<int> ringR_{0};

	rack::dsp::RingBuffer<uint8_t, 8192> midiInQueue_;
	rack::dsp::RingBuffer<uint8_t, 8192> midiOutQueue_;
	float transportBpm_ = 120.f;
	double beat_ = 0.0;

	// frame snapshot
	std::mutex frameMutex_;
	Frame frame_;
	bool frameValid_ = false;

	void fireEvent(const Event& e);
	void fillTransport();
	void drainMidiInternal();
	void flushMediaEvents();
	void drawSnapshot();
	void readParams();
	uint32 callP(wasm_function_inst_t f);
	int32 callI(wasm_function_inst_t f);

	int64_t frameCount_ = 0;
};

} // namespace vibe
