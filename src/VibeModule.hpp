/*
 * VibeModule – the VCV Rack module around one VibeHost.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "VibePlugin.hpp"
#include "VibeHost.hpp"
#include <atomic>

namespace vibe {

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
	// the display's bottom soft-key bar on the F1–F6 buttons:
	// 0 = auto (detect it in the frame), 1 = always, 2 = off
	int softkeyBarMode = 0;
	int barDetected = -1;        // -1 undecided (until a few frames), 0 no bar, 1 bar; per firmware load
	int slotX[6] = {0, 80, 160, 240, 320, 400};   // per soft key: the caption's source column range
	int slotW[6] = {80, 80, 80, 80, 80, 80};
	int barNvg = -1;             // NVG image of the soft-key bar (built by the widget's draw)
	uint32_t barVersion = 0;     // frame seq the bar image was built from

	bool softkeyBarActive() const {
		return softkeyBarMode == 1 || (softkeyBarMode == 0 && barDetected != 0);
	}

	void process(const ProcessArgs& args) override;
	void onSampleRateChange() override;

	json_t* dataToJson() override;
	void dataFromJson(json_t* root) override;

	void loadFirmware(const std::string& path);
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
