/*
 * VibeModule.cpp
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "VibeModule.hpp"
#include "osdialog.h"

#include <cmath>

namespace vibe {

static const int kBtnIds[] = {
	kBtnF1, kBtnF2, kBtnF3, kBtnF4, kBtnF5, kBtnF6,
	kBtnShift, kBtnOctDown, kBtnOctUp, kBtnEnter,
	kBtnK1, kBtnK2, kBtnK3, kBtnK4, kBtnK5, kBtnK6,
	kBtnReturn, kBtnHome, kBtnLeft, kBtnMenu, kBtnRight,
	kBtnRec, kBtnStop, kBtnPlay,
};

static int midiLen(uint8_t st) {
	if (st < 0x80)
		return 0;
	switch (st & 0xF0) {
		case 0xC0:
		case 0xD0: return 2;
		default: return 3;
	}
}

VibeModule::VibeModule() {
	config(NUM_PARAMS, NUM_INPUTS, NUM_OUTPUTS, NUM_LIGHTS);
	for (int i = 0; i < kEncCount; i++)
		configParam(ENC_1_PARAM + i, -1.f, 1.f, 0.f, string::f("Encoder %d", i + 1));
	for (int i = 0; i < (int)LENGTHOF(kBtnIds); i++)
		configParam(BTN_F1_PARAM + i, 0.f, 1.f, 0.f);
	for (int i = 0; i < 16; i++)
		configParam(PAD_1_PARAM + i, 0.f, 1.f, 0.f, string::f("Pad %d", i + 1));

	configInput(INL_INPUT, "IN 1 (L)");
	configInput(INR_INPUT, "IN 2 (R)");
	configInput(PEDAL_INPUT, "Pedal (CV/Expr or Gate)");
	configInput(MIDI_INPUT, "MIDI");
	configInput(SYNC_INPUT, "Clock / Sync");
	configInput(VOCT_INPUT, "V/OCT (1 V/oct to the firmware's CV in; poly: channel = MIDI channel)");
	configInput(GATE_INPUT, "Gate (note on/off to the firmware; poly: channel = MIDI channel)");
	configOutput(OUTL_OUTPUT, "OUT L");
	configOutput(OUTR_OUTPUT, "OUT R");
	configOutput(CV_OUTPUT, "CV out");
	configOutput(GATE_OUTPUT, "Gate out");
	configOutput(MIDI_OUTPUT, "MIDI out");
}

VibeModule::~VibeModule() {
	if (host.ok())
		host.sendSaveEvent();
}

void VibeModule::ensureStoreDir() {
	if (firmwarePath.empty())
		return;
	std::string id = host.firmwareId();
	if (id.empty())
		id = "firmware";
	host.setStoreDir(asset::user("VibeFM/store/" + id));
	if (!mediaFolder.empty())
		host.mediaSetFolder(mediaFolder);
}

void VibeModule::loadFirmware(const std::string& path) {
	if (host.ok())
		host.sendSaveEvent();
	host.setSampleRate(APP->engine->getSampleRate());
	std::string err;
	if (!host.loadWasm(path, &err)) {
		firmwarePath = "";
		osdialog_message(OSDIALOG_WARNING, OSDIALOG_OK, err.c_str());
		return;
	}
	firmwarePath = path;
	ensureStoreDir();
	host.transportTempo(120.f);
	inLen_ = outPos_ = outLen_ = 0;
	// re-run the soft-key bar detection for the new firmware
	barDetected = -1;
	barVersion = 0;
	barCheckTime = 0;
	barStreak = 0;
	// and the control check: the wheels and buttons must keep the VSTi
	// functions with every firmware
	verifyControls();
}

void VibeModule::verifyControls() {
	// control parity with the VSTi: the converted FM-1 firmwares' shim maps
	// VE_1..4 = Knob 1-4, VE_A = SELECT, VE_B = B (algorithm) and
	// VE_DATA = DATA (presets; SHIFT: SELECT) and names exactly those in its
	// param list. When the firmware says the same, the VSTi functions are
	// verified; anything else (a native VIBE firmware) gets the honest
	// A / B / DATA wheels and, when it talks Link, its own names.
	static const char* const kFm1Ids[7] = {"knob1", "knob2", "knob3", "knob4", "select", "algorithm", "presets"};
	fm1Controls = host.ok() && host.paramCount() == 7;
	for (int i = 0; fm1Controls && i < 7; i++)
		fm1Controls = host.paramId(i) == kFm1Ids[i];
	if (fm1Controls)
		fprintf(stderr, "[VibeFM] controls verified (VSTi parity): K1-K4 = Knob 1-4, SELECT = select, B = algorithm, DATA = presets, SHIFT+DATA = SELECT\n");
	else
		fprintf(stderr, "[VibeFM] firmware exposes %d params, not the FM-1 set - wheels act as A / B / DATA, names from Link when the firmware says them\n", host.ok() ? host.paramCount() : 0);
}

void VibeModule::onSampleRateChange() {
	host.reinit(APP->engine->getSampleRate());
}

void VibeModule::sendButton(int id, bool down) {
	host.pushEvent({kEventButton, (uint8_t)id, (uint8_t)(down ? 1 : 0), {0, 0, 0}, 0.f});
}

void VibeModule::processMidi() {
	midi::Message msg;
	int64_t maxFrame = std::min<int64_t>(internal_ + 128, (int64_t)1 << 60);
	while (midiInput_.tryPop(&msg, maxFrame)) {
		if (msg.bytes.empty())
			continue;
		uint8_t b0 = (uint8_t)msg.bytes[0];
		if (b0 == 0xF0) {
			host.sysexIn(msg.bytes.data(), (int)msg.bytes.size());
		}
		else if (b0 == 0xFA) {
			host.transportPlay(true);
			transportPlaying_ = true;
		}
		else if (b0 == 0xFC) {
			host.transportPlay(false);
			transportPlaying_ = false;
		}
		else if (b0 >= 0xF8) {
			// clock ticks: keep the transport playing position moving
		}
		else if (b0 >= 0x80) {
			host.midiIn(msg.bytes.data(), midiLen(b0));
		}
	}
}

void VibeModule::flushBlock(int n) {
	// controls are sampled once per firmware block
	static const float kDetentScale = 8.f;
	for (int i = 0; i < kEncCount; i++) {
		float v = params[ENC_1_PARAM + i].getValue();
		float d = (v - encPrev_[i]) * kDetentScale;
		if (std::fabs(d) >= 0.02f) {
			host.pushEvent({kEventEncoder, (uint8_t)i, 0, {0, 0, 0}, d});
			encPrev_[i] = v;
		}
		else if (std::fabs(v - encPrev_[i]) >= 0.001f) {
			encPrev_[i] = v;
		}
	}

	uint16_t state = 0;
	for (int i = 0; i < (int)LENGTHOF(kBtnIds); i++)
		if (params[BTN_F1_PARAM + i].getValue() > 0.5f)
			state |= 1 << i;
	uint16_t changed = state ^ buttonState_;
	if (changed) {
		for (int i = 0; i < (int)LENGTHOF(kBtnIds); i++) {
			if (!(changed & (1 << i)))
				continue;
			bool down = (state >> i) & 1;
			sendButton(kBtnIds[i], down);
			// STOP stops the whole transport; PLAY starts it again from the
			// top (transportPlay resets the beat), so sequences start in sync
			if (down && kBtnIds[i] == kBtnStop) {
				transportPlaying_ = false;
				host.transportPlay(false);
			}
			else if (down && kBtnIds[i] == kBtnPlay) {
				transportPlaying_ = true;
				host.transportPlay(true);
			}
		}
		buttonState_ = state;
	}

	uint16_t pads = 0;
	for (int i = 0; i < 16; i++)
		if (params[PAD_1_PARAM + i].getValue() > 0.5f)
			pads |= 1 << i;
	uint16_t padChanged = pads ^ padState_;
	if (padChanged) {
		for (int i = 0; i < 16; i++) {
			if (padChanged & (1 << i)) {
				bool down = (pads >> i) & 1;
				host.pushEvent({kEventPad, (uint8_t)i, (uint8_t)(down ? 1 : 0), {0, 0, 0}, down ? 1.f : 0.f});
			}
		}
		padState_ = pads;
	}

	if (params[BTN_PLAY_PARAM].getValue() > 0.5f && !transportPlaying_) {
		host.transportPlay(true);
		transportPlaying_ = true;
	}
	if (params[BTN_STOP_PARAM].getValue() > 0.5f && transportPlaying_) {
		host.transportPlay(false);
		transportPlaying_ = false;
	}

	if (host.wantsMenu())
		menuRequest_.store(true, std::memory_order_release);
	if (host.wantsRestart() && !firmwarePath.empty()) {
		std::string p = firmwarePath;
		loadFirmware(p);
	}

	processMidi();

	// pedal: gate (0/10 V) or expression CV (0..10 V)
	if (inputs[PEDAL_INPUT].isConnected() && host.ok()) {
		float v = inputs[PEDAL_INPUT].getVoltage();
		if (v < 0.1f) {
			if (cvPedalSent_) {
				host.pushEvent({kEventPedal, 0, 0, {0, 0, 0}, 0.f});   // switch up
				host.pushEvent({kEventPedal, 1, 0, {0, 0, 0}, 0.f});   // expr 0
				cvPedalSent_ = false;
			}
		}
		else if (v > 9.f) {
			if (!cvPedalSent_) {
				host.pushEvent({kEventPedal, 0, 1, {0, 0, 0}, 0.f});
				cvPedalSent_ = true;
			}
		}
		else {
			host.pushEvent({kEventPedal, 1, 1, {0, 0, 0}, v / 10.f});
		}
	}

	if (!host.ok()) {
		for (int i = 0; i < n; i++) {
			outAccL_[i] = 0.f;
			outAccR_[i] = 0.f;
		}
		outLen_ = n;
		outPos_ = 0;
		return;
	}

	bool anyIn = inputs[INL_INPUT].isConnected() || inputs[INR_INPUT].isConnected();
	host.setCvIn(inputs[VOCT_INPUT].getVoltage());
	host.processBlock(anyIn ? inAccL_ : nullptr, anyIn ? inAccR_ : nullptr, outAccL_, outAccR_, n);
	outLen_ = n;
	outPos_ = 0;

	// rear panel CV/gate out
	float cvOut = 0.f, gateOut = 0.f;
	if (host.readRear(&cvOut, &gateOut)) {
		outputs[CV_OUTPUT].setVoltage(cvOut * 10.f);
		outputs[GATE_OUTPUT].setVoltage(gateOut > 0.5f ? 10.f : 0.f);
	}

	// MIDI out
	auto out = host.drainMidiOut();
	for (size_t i = 0; i < out.size();) {
		int len = midiLen(out[i]);
		if (len == 0)
			len = (int)std::min<size_t>(3, out.size() - i);
		rack::midi::Message m;
		m.bytes.assign(out.begin() + i, out.begin() + i + len);
		midiOutput_.sendMessage(m);
		i += len;
	}
}

void VibeModule::process(const ProcessArgs& args) {
	// clock sync: rising edges come as VIBE_EV_CLOCK (value = seconds since the
	// previous pulse) and also set the transport tempo for older firmwares.
	// The transport is NOT started here: playing stays under the PLAY/STOP
	// buttons (and MIDI start/stop).
	syncSeconds_ += args.sampleTime;
	if (inputs[SYNC_INPUT].isConnected() && syncTrigger_.process(inputs[SYNC_INPUT].getVoltage())) {
		if (syncSeconds_ >= 0.0005f && syncSeconds_ <= 4.f) {
			host.pushEvent({kEventClock, 0, 1, {0, 0, 0}, syncSeconds_});
			host.transportTempo(clamp(60.f / syncSeconds_, 20.f, 300.f));
		}
		syncSeconds_ = 0.f;
	}

	// gate input: a rising edge plays the note from V/OCT (as MIDI, so the
	// firmware sees it like a note from a keyboard), the falling edge stops it.
	// While the gate is HELD, a changed V/OCT re-triggers the note: a
	// MIDI-to-CV interface often keeps the gate high and only moves V/OCT.
	// Polyphonic cables: VCV channel n plays on MIDI channel n.
	if (inputs[GATE_INPUT].isConnected()) {
		int ngate = inputs[GATE_INPUT].getChannels();
		if (ngate < 1)
			ngate = 1;
		bool voctPoly = inputs[VOCT_INPUT].getChannels() > 1;
		for (int c = 0; c < ngate; c++) {
			float g = inputs[GATE_INPUT].getVoltage(c);
			float v = inputs[VOCT_INPUT].getVoltage(voctPoly ? c : 0);
			int note = (int)std::lround(v * 12.f) + 60;
			if (note < 0)
				note = 0;
			if (note > 127)
				note = 127;
			if (!gateOn_[c]) {
				if (g >= 1.f) {
					gateNote_[c] = note;
					gateOn_[c] = true;
					uint8_t m[3] = {(uint8_t)(0x90 | c), (uint8_t)note, 100};
					host.midiIn(m, 3);
				}
			}
			else if (g <= 0.5f) {
				uint8_t m[3] = {(uint8_t)(0x80 | c), (uint8_t)gateNote_[c], 0};
				host.midiIn(m, 3);
				gateOn_[c] = false;
			}
			else if (note != gateNote_[c]) {
				uint8_t off[3] = {(uint8_t)(0x80 | c), (uint8_t)gateNote_[c], 0};
				uint8_t on[3] = {(uint8_t)(0x90 | c), (uint8_t)note, 100};
				host.midiIn(off, 3);
				host.midiIn(on, 3);
				gateNote_[c] = note;
			}
		}
		for (int c = ngate; c < kMaxChannels; c++) {
			if (gateOn_[c]) {
				uint8_t m[3] = {(uint8_t)(0x80 | c), (uint8_t)gateNote_[c], 0};
				host.midiIn(m, 3);
				gateOn_[c] = false;
			}
		}
	}
	else {
		for (int c = 0; c < kMaxChannels; c++) {
			if (gateOn_[c]) {
				uint8_t m[3] = {(uint8_t)(0x80 | c), (uint8_t)gateNote_[c], 0};
				host.midiIn(m, 3);
				gateOn_[c] = false;
			}
		}
	}

	// batch one sample in, one sample out (128-frame blocks run the firmware)
	inAccL_[inLen_] = inputs[INL_INPUT].getVoltage();
	inAccR_[inLen_] = inputs[INR_INPUT].isConnected() ? inputs[INR_INPUT].getVoltage() : inAccL_[inLen_];
	inLen_++;
	if (inLen_ >= kBlock) {
		// flushBlock reads the accumulated inputs itself
		flushBlock(kBlock);
		inLen_ = 0;
	}

	float l = outPos_ < outLen_ ? outAccL_[outPos_] : 0.f;
	float r = outPos_ < outLen_ ? outAccR_[outPos_] : 0.f;
	if (outPos_ < outLen_)
		outPos_++;
	outputs[OUTL_OUTPUT].setVoltage(l);
	outputs[OUTR_OUTPUT].setVoltage(r);
}

json_t* VibeModule::dataToJson() {
	json_t* root = json_object();
	json_object_set_new(root, "firmwarePath", json_string(firmwarePath.c_str()));
	json_object_set_new(root, "mediaFolder", json_string(mediaFolder.c_str()));
	json_object_set_new(root, "showNavKeys", json_boolean(showNavKeys));
	json_object_set_new(root, "softkeyBarMode", json_integer(softkeyBarMode));
	return root;
}

void VibeModule::dataFromJson(json_t* root) {
	json_t* mf = json_object_get(root, "mediaFolder");
	if (mf && json_is_string(mf))
		mediaFolder = json_string_value(mf);
	json_t* snk = json_object_get(root, "showNavKeys");
	if (snk)
		showNavKeys = json_is_true(snk);
	json_t* sbm = json_object_get(root, "softkeyBarMode");
	if (sbm && json_is_integer(sbm))
		softkeyBarMode = (int)json_integer_value(sbm);
	else {
		// pre-2.0.14 saved a bool
		json_t* skb = json_object_get(root, "softkeysOnButtons");
		if (skb)
			softkeyBarMode = json_is_true(skb) ? 1 : 2;
	}
	json_t* fw = json_object_get(root, "firmwarePath");
	if (fw && json_is_string(fw)) {
		std::string p = json_string_value(fw);
		if (!p.empty() && rack::system::isFile(p))
			loadFirmware(p);
	}
}

} // namespace vibe
