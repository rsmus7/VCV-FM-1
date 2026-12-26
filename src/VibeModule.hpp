/*
 * VibeModule – the VCV Rack module around one VibeHost.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "VibePlugin.hpp"
#include "VibeHost.hpp"
#include <atomic>
#include <map>
#include <vector>

namespace vibe {

/* does the strip look like a soft-key bar (a few blocks of buttons on a
   quiet background), and where do its six captions sit? */
// quiet background), and where do its six captions sit?
inline bool detectSoftkeyBar(const Frame& f, int* slotX, int* slotW) {
	const int barY = kDisplayH - 38;
	// dominant color of the strip
	std::map<uint16_t, int> cnt;
	for (int y = barY; y < kDisplayH; y++)
		for (int x = 0; x < kDisplayW; x += 2)
			cnt[f.fb[y * kDisplayW + x]]++;
	uint16_t bg = 0;
	int bgN = 0;
	for (auto& kv : cnt)
		if (kv.second > bgN) {
			bgN = kv.second;
			bg = kv.first;
		}
	auto diff = [](uint16_t a, uint16_t b) {
		int dr = (int)(((a >> 11) & 0x1F) - ((b >> 11) & 0x1F));
		int dg = (int)(((a >> 5) & 0x3F) - ((b >> 5) & 0x3F));
		int db = (int)((a & 0x1F) - (b & 0x1F));
		dr = dr < 0 ? -dr : dr;
		dg = dg < 0 ? -dg : dg;
		db = db < 0 ? -db : db;
		return dr > 9 || dg > 12 || db > 9;   // ~28/255 in each channel
	};
	uint8_t act[kDisplayW] = {0};
	for (int x = 0; x < kDisplayW; x++) {
		int a = 0;
		for (int y = barY; y < kDisplayH; y++)
			if (diff(f.fb[y * kDisplayW + x], bg))
				a++;
		act[x] = (uint8_t)(a >= 6 ? 1 : 0);
	}
	// runs of active columns, tiny gaps merged (real bars have ~6 px gaps)
	std::vector<int> starts, widths;
	int run = -1, gap = 0;
	for (int x = 0; x <= kDisplayW; x++) {
		bool on = x < kDisplayW && act[x];
		if (on && run < 0) {
			run = x;
			gap = 0;
		}
		else if (on) {
			gap = 0;
		}
		else if (run >= 0) {
			gap++;
			if (gap > 4 || x == kDisplayW) {
				int w = x - gap - run + 1;
				if (w >= 20 && w <= 120) {
					starts.push_back(run);
					widths.push_back(w);
				}
				run = -1;
			}
		}
	}
	int n = (int)starts.size();
	if (n < 4 || n > 8)
		return false;
	// assign the runs to the six expected slots by their centers
	int xs[6], ws[6];
	bool got[6] = {false};
	for (int i = 0; i < 6; i++) {
		xs[i] = i * 80;
		ws[i] = 80;
	}
	for (int r = 0; r < n; r++) {
		// wide runs are page blocks / margins (e.g. parameter rows with
		// solid pillars at the display edges), not key captions
		if (widths[r] > 78)
			continue;
		int c = starts[r] + widths[r] / 2;
		int best = -1, bestD = 1 << 30;
		for (int i = 0; i < 6; i++) {
			int d = c - (i * 80 + 40);
			if (d < 0)
				d = -d;
			if (d < bestD) {
				bestD = d;
				best = i;
			}
		}
		if (best >= 0 && bestD <= 45 && (!got[best] || widths[r] > ws[best])) {
			got[best] = true;
			xs[best] = starts[r] - 4 < 0 ? 0 : starts[r] - 4;
			ws[best] = widths[r] + 8 > 120 ? 120 : widths[r] + 8;
			if (xs[best] + ws[best] > kDisplayW)
				ws[best] = kDisplayW - xs[best];
		}
	}
	int assigned = 0;
	for (int i = 0; i < 6; i++)
		assigned += got[i];
	// a real house-layout bar names all or nearly all six keys; pages with
	// only a few scattered captions (parameter rows) stay uncounted
	if (assigned < 5)
		return false;
	for (int i = 0; i < 6; i++) {
		slotX[i] = xs[i];
		slotW[i] = ws[i];
	}
	return true;
}


class VibeModule : public Module {
public:
	VibeModule();
	~VibeModule() override;

	enum ParamIds {
		ENC_1_PARAM, ENC_2_PARAM, ENC_3_PARAM, ENC_4_PARAM,
		ENC_A_PARAM, ENC_B_PARAM, ENC_DATA_PARAM,
		BTN_F1_PARAM, BTN_F2_PARAM, BTN_F3_PARAM, BTN_F4_PARAM, BTN_F5_PARAM, BTN_F6_PARAM,
		BTN_SHIFT_PARAM, BTN_OCTDOWN_PARAM, BTN_OCTUP_PARAM, BTN_ENTER_PARAM,
		BTN_K1_PARAM, BTN_K2_PARAM, BTN_K3_PARAM, BTN_K4_PARAM, BTN_K5_PARAM, BTN_K6_PARAM,
		BTN_RETURN_PARAM, BTN_HOME_PARAM, BTN_LEFT_PARAM, BTN_MENU_PARAM, BTN_RIGHT_PARAM,
		BTN_REC_PARAM, BTN_STOP_PARAM, BTN_PLAY_PARAM, BTN_DATAPUSH_PARAM,
		PAD_1_PARAM, PAD_2_PARAM, PAD_3_PARAM, PAD_4_PARAM,
		PAD_5_PARAM, PAD_6_PARAM, PAD_7_PARAM, PAD_8_PARAM,
		PAD_9_PARAM, PAD_10_PARAM, PAD_11_PARAM, PAD_12_PARAM,
		PAD_13_PARAM, PAD_14_PARAM, PAD_15_PARAM, PAD_16_PARAM,
		NUM_PARAMS
	};
	enum InputIds {
		INL_INPUT, INR_INPUT,
		PEDAL_INPUT,
		MIDI_INPUT,
		SYNC_INPUT,
		VOCT_INPUT,
		GATE_INPUT,
		NUM_INPUTS
	};
	enum OutputIds {
		OUTL_OUTPUT, OUTR_OUTPUT,
		CV_OUTPUT, GATE_OUTPUT,
		MIDI_OUTPUT,
		NUM_OUTPUTS
	};
	enum LightIds { NUM_LIGHTS };

	Host host;
	std::atomic<bool> menuRequest_{false};
	Frame frameCache;   // latest draw snapshot, for the widgets

	std::string firmwarePath;
	bool showNavKeys = false;   // ENTER RETURN LEFT MENU RIGHT buttons (hidden by default)
	// the load-time control check (verifyControls): the firmware exposes the
	// FM-1 param set, so the wheels keep the VSTi functions (SELECT / B /
	// DATA with SHIFT+DATA = SELECT); a native VIBE firmware gets A / B / DATA
	bool fm1Controls = false;
	// the display's bottom soft-key bar on the F1–F6 buttons:
	// 0 = auto (detect it in the frame), 1 = always, 2 = off
	int softkeyBarMode = 0;
	int barDetected = -1;        // -1 undecided (until a few frames), 0 no bar, 1 bar; per firmware load
	int slotX[6] = {0, 80, 160, 240, 320, 400};   // per soft key: the caption's source column range
	int slotW[6] = {80, 80, 80, 80, 80, 80};
	int barNvg = -1;             // NVG image of the soft-key bar (built by the widget's draw)
	uint32_t barVersion = 0;     // frame seq the bar image was built from
	double barCheckTime = 0;     // wall time of the last detection check (throttle)
	int barStreak = 0;           // consecutive detection verdicts: >0 bar, <0 no bar
	bool slotEmpty[6] = {};      // per key: the copied slot pixels are flat (no caption)

	bool softkeyBarActive() const {
		if (softkeyBarMode == 2)
			return false;
		// a firmware that names its keys (vibe_label) gets text buttons in
		// every bar mode, like the VSTi UI - only label-less firmwares
		// (captions drawn only as pixels) use the detected bar
		for (int i = 0; i < 6; i++)
			if (frameCache.labels[i][0] > ' ')
				return false;
		if (softkeyBarMode == 1)
			return true;
		return barDetected == 1;
	}

	void process(const ProcessArgs& args) override;
	void onSampleRateChange() override;

	json_t* dataToJson() override;
	void dataFromJson(json_t* root) override;


	void loadFirmware(const std::string& path);
	void verifyControls();
	void ensureStoreDir();
	void sendKey(int id, bool down) {
		host.pushEvent({kEventKey, (uint8_t)id, (uint8_t)(down ? 1 : 0), {0, 0, 0}, down ? 0.8f : 0.f});
	}
	void sendEncoderPush(int encId, bool down) {
		int btn = kBtnDataPush;
		if (encId <= 3)
			btn = kBtnX1 + encId;
		else if (encId == 4)
			btn = kBtnX1 + 4;
		else if (encId == 5)
			btn = kBtnX1 + 5;
		sendButton(btn, down);
	}
	void setMediaFolder(const std::string& dir) {
		mediaFolder = dir;
		if (host.ok())
			host.mediaSetFolder(dir);
	}
	std::string getMediaFolder() const { return mediaFolder; }

private:
	void sendButton(int id, bool down);
	void flushBlock(int n);
	void processMidi();

	rack::dsp::SchmittTrigger syncTrigger_;
	float syncSeconds_ = 0.f;

	std::string mediaFolder;
	uint16_t padState_ = 0;
	uint16_t buttonState_ = 0;
	float encPrev_[kEncCount] = {0.f};

	// sample batching (the firmware runs in 128-frame blocks)
	static constexpr int kBlock = 128;
	float inAccL_[kBlock], inAccR_[kBlock];
	float outAccL_[kBlock], outAccR_[kBlock];
	int inLen_ = 0, outPos_ = 0, outLen_ = 0;
	int64_t internal_ = 0;

	rack::midi::InputQueue midiInput_;
	rack::midi::Output midiOutput_;
	bool transportPlaying_ = false;
	bool cvPedalSent_ = false;
	static constexpr int kMaxChannels = 16;
	bool gateOn_[kMaxChannels] = {};    // per VCV channel: gate hysteresis state
	int gateNote_[kMaxChannels] = {};   // per VCV channel: the MIDI note sent last
};

} // namespace vibe
