/*
 * VibeWidget.cpp – panel, display, encoders, buttons, pads, context menu.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "VibeModule.hpp"
#include "osdialog.h"

#include <algorithm>
#include <cmath>

namespace vibe {

static NVGcolor rgb(uint32_t c) {
	return nvgRGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
}

static const char* kBtnNames[kBtnCount] = {
	"F1", "F2", "F3", "F4", "F5", "F6",
	"SHIFT", "OCT-", "OCT+", "ENTER",
	"K1", "K2", "K3", "K4", "K5", "K6",
	"RETURN", "HOME", "LEFT", "MENU", "RIGHT",
	"REC", "STOP", "PLAY", "DATA",
};

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------

struct VibeDisplay : OpaqueWidget {
	VibeModule* module = nullptr;
	Frame frame;
	std::vector<uint32_t> rgba;
	int nvgImg = -1;
	bool held = false;
	Vec dragPos;

	VibeDisplay() {
		box.size = Vec(400, 266.667f);
		rgba.resize(kDisplayW * kDisplayH, 0xFF000000);
	}

	~VibeDisplay() override {
		if (nvgImg >= 0 && APP && APP->window)
			nvgDeleteImage(APP->window->vg, nvgImg);
	}

	void draw(const DrawArgs& args) override {
		if (module && module->host.copyFrame(&frame)) {
			for (int i = 0; i < kDisplayW * kDisplayH; i++) {
				uint16_t px = frame.fb[i];
				uint8_t r = (((px >> 11) & 0x1F) << 3) | (((px >> 11) & 0x1F) >> 2);
				uint8_t g = (((px >> 5) & 0x3F) << 2) | (((px >> 5) & 0x3F) >> 4);
				uint8_t b = ((px & 0x1F) << 3) | ((px & 0x1F) >> 2);
				rgba[i] = 0xFF000000u | (uint32_t(b) << 16) | (uint32_t(g) << 8) | r;
			}
			if (nvgImg >= 0)
				nvgDeleteImage(args.vg, nvgImg);
			nvgImg = nvgCreateImageRGBA(args.vg, kDisplayW, kDisplayH, 0, (const unsigned char*)rgba.data());
		}

		// bezel
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 8);
		nvgFillColor(args.vg, nvgRGB(0x14, 0x14, 0x16));
		nvgFill(args.vg);

		if (nvgImg >= 0) {
			nvgBeginPath(args.vg);
			nvgRect(args.vg, 2, 2, box.size.x - 4, box.size.y - 4);
			NVGpaint p = nvgImagePattern(args.vg, 2, 2, box.size.x - 4, box.size.y - 4, 0, nvgImg, 1.0f);
			nvgFillPaint(args.vg, p);
			nvgFill(args.vg);
		}
		else {
			nvgBeginPath(args.vg);
			nvgRect(args.vg, 2, 2, box.size.x - 4, box.size.y - 4);
			nvgFillColor(args.vg, nvgRGB(0x0a, 0x0a, 0x0c));
			nvgFill(args.vg);
			nvgFillColor(args.vg, nvgRGB(0x70, 0x70, 0x70));
			nvgFontSize(args.vg, 16);
			nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			nvgText(args.vg, box.size.x / 2, box.size.y / 2, "No firmware loaded", NULL);
			nvgText(args.vg, box.size.x / 2, box.size.y / 2 + 20, "Right-click: Load firmware (.wasm / .zip)", NULL);
		}
	}

	Vec toDisplayPx(Vec pos) {
		float x = math::rescale(pos.x, 2.f, box.size.x - 2.f, 0.f, (float)kDisplayW);
		float y = math::rescale(pos.y, 2.f, box.size.y - 2.f, 0.f, (float)kDisplayH);
		return Vec(clamp((int)x, 0, kDisplayW - 1), clamp((int)y, 0, kDisplayH - 1));
	}

	void onButton(const ButtonEvent& e) override {
		if (module && module->host.ok()) {
			Vec p = toDisplayPx(e.pos);
			if (e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
				held = true;
				dragPos = e.pos;
				module->host.touchDown((int)p.x, (int)p.y);
				e.consume(this);
				return;
			}
			else if (e.action == GLFW_RELEASE && e.button == GLFW_MOUSE_BUTTON_LEFT && held) {
				held = false;
				module->host.touchUp((int)p.x, (int)p.y);
				e.consume(this);
				return;
			}
		}
		OpaqueWidget::onButton(e);
	}

	void onDragMove(const DragMoveEvent& e) override {
		if (held && module && module->host.ok()) {
			dragPos = dragPos.plus(e.mouseDelta);
			Vec p = toDisplayPx(dragPos);
			module->host.touchMove((int)p.x, (int)p.y);
			e.consume(this);
			return;
		}
		OpaqueWidget::onDragMove(e);
	}
};

// ---------------------------------------------------------------------------
// Encoder (endless): pushes detent events directly; ring = the firmware's value
// ---------------------------------------------------------------------------

struct VibeEncoder : ParamWidget {
	VibeModule* module = nullptr;
	int encId = 0;
	float angle = 0.f;
	float acc = 0.f;
	bool held = false;
	bool pushSent = false;
	float dragDist = 0.f;

	VibeEncoder() {
		box.size = Vec(34, 34);
	}

	void emitDetents() {
		if (!module)
			return;
		while (acc >= 1.f) {
			module->host.pushEvent({kEventEncoder, (uint8_t)encId, 0, {0, 0, 0}, 1.f});
			acc -= 1.f;
			angle += 15.f;
		}
		while (acc <= -1.f) {
			module->host.pushEvent({kEventEncoder, (uint8_t)encId, 0, {0, 0, 0}, -1.f});
			acc += 1.f;
			angle -= 15.f;
		}
	}

	void onButton(const ButtonEvent& e) override {
		if (e.button == GLFW_MOUSE_BUTTON_LEFT && module) {
			if (e.action == GLFW_PRESS) {
				held = true;
				dragDist = 0.f;
				pushSent = true;
				module->sendEncoderPush(encId, true);
				e.consume(this);
				return;
			}
			else if (e.action == GLFW_RELEASE) {
				if (held && pushSent)
					module->sendEncoderPush(encId, false);
				pushSent = false;
				held = false;
				e.consume(this);
				return;
			}
		}
		ParamWidget::onButton(e);
	}

	void onDragStart(const DragStartEvent& e) override {
		acc = 0;
		ParamWidget::onDragStart(e);
	}

	void onDragMove(const DragMoveEvent& e) override {
		dragDist += std::fabs(e.mouseDelta.x) + std::fabs(e.mouseDelta.y);
		if (pushSent && dragDist > 2.f) {
			if (module)
				module->sendEncoderPush(encId, false);
			pushSent = false;
		}
		acc += -e.mouseDelta.y * 0.04f;
		emitDetents();
		e.consume(this);
	}

	void onHoverScroll(const HoverScrollEvent& e) override {
		acc += (e.scrollDelta.y > 0 ? 1.f : -1.f);
		emitDetents();
		e.consume(this);
	}

	void onDragEnd(const DragEndEvent& e) override {
		if (acc > 0.5f || acc < -0.5f)
			emitDetents();
		ParamWidget::onDragEnd(e);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1 || !module) {
			ParamWidget::drawLayer(args, layer);
			return;
		}
		Vec c = box.size.div(2);
		float radius = box.size.x / 2 - 2;

		// ring (the firmware's knob value, SDK 29)
		if (module && module->host.ok()) {
			const Frame& f = module->frameCache;
			int bipolar = (int)f.leds[356 + 4 * encId];
			float ring;
			memcpy(&ring, &f.leds[328 + 4 * encId], 4);
			if (bipolar == 2 || bipolar == 3) {
				float start, end;
				if (bipolar == 3) {
					float r = clamp(ring, 0.f, 1.f);
					start = -M_PI_2 - M_PI * r;
					end = -M_PI_2 + M_PI * r;
				}
				else {
					float r = clamp(ring, 0.f, 1.f);
					start = -M_PI_2;
					end = -M_PI_2 + 2.f * float(M_PI) * r;
				}
				nvgBeginPath(args.vg);
				nvgArc(args.vg, c.x, c.y, radius + 2, start, end, NVG_CW);
				nvgStrokeWidth(args.vg, 3);
				nvgStrokeColor(args.vg, nvgRGB(0x6e, 0xe7, 0xa8));
				nvgStroke(args.vg);
			}
		}

		// knob body
		nvgBeginPath(args.vg);
		nvgCircle(args.vg, c.x, c.y, radius);
		nvgFillColor(args.vg, nvgRGB(0x2a, 0x2a, 0x2e));
		nvgFill(args.vg);
		nvgStrokeWidth(args.vg, 1.5);
		nvgStrokeColor(args.vg, nvgRGB(0x50, 0x50, 0x55));
		nvgStroke(args.vg);

		// indicator
		float a = angle * float(M_PI) / 180.f;
		nvgBeginPath(args.vg);
		nvgMoveTo(args.vg, c.x, c.y);
		nvgLineTo(args.vg, c.x + std::sin(a) * (radius - 3), c.y - std::cos(a) * (radius - 3));
		nvgStrokeWidth(args.vg, 3);
		nvgStrokeColor(args.vg, nvgRGBf(0.95f, 0.95f, 0.95f));
		nvgStroke(args.vg);
	}
};

// ---------------------------------------------------------------------------
// Button / Pad
// ---------------------------------------------------------------------------

struct VibeKey : ParamWidget {
	VibeModule* module = nullptr;
	int btnId = 0;
	int padId = 0;
	bool isPad = false;
	bool latch = false;   // click toggles and stays down (SHIFT), like holding it on the hardware

	VibeKey() {}

	int paramIndex() const {
		if (isPad)
			return VibeModule::PAD_1_PARAM + padId;
		return VibeModule::BTN_F1_PARAM + btnId;
	}

	// LED color from the frame
	bool led(uint32_t* color, float* level) {
		if (!module)
			return false;
		const Frame& f = module->frameCache;
		uint32_t c;
		float l;
		if (isPad) {
			memcpy(&c, &f.leds[4 * padId], 4);
			memcpy(&l, &f.leds[64 + 4 * padId], 4);
		}
		else {
			memcpy(&c, &f.leds[128 + 4 * btnId], 4);
			memcpy(&l, &f.leds[228 + 4 * btnId], 4);
		}
		*color = c;
		*level = l;
		return c != 0 && l > 0.01f;
	}

	void onButton(const ButtonEvent& e) override {
		if (!getParamQuantity()) {
			ParamWidget::onButton(e);
			return;
		}
		if (e.button == GLFW_MOUSE_BUTTON_LEFT) {
			if (e.action == GLFW_PRESS) {
				if (latch) {
					ParamQuantity* pq = getParamQuantity();
					pq->setValue(pq->getValue() > 0.5f ? 0.f : 1.f);
				}
				else {
					getParamQuantity()->setValue(1.f);
				}
				e.consume(this);
				return;
			}
			else if (e.action == GLFW_RELEASE) {
				if (!latch)
					getParamQuantity()->setValue(0.f);
				e.consume(this);
				return;
			}
		}
		ParamWidget::onButton(e);
	}

	void onDragStart(const DragStartEvent& e) override {
		// Pads behave like keys: press on drag start
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1 || !module) {
			ParamWidget::drawLayer(args, layer);
			return;
		}
		ParamQuantity* pq = getParamQuantity();
		bool pressed = pq && pq->getValue() > 0.5f;
		uint32_t c;
		float l;
		bool lit = led(&c, &l);

		nvgBeginPath(args.vg);
		if (isPad)
			nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 5);
		else
			nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 4);
		NVGcolor base = pressed ? nvgRGB(0x8a, 0x8a, 0x90) : nvgRGB(0x3a, 0x3a, 0x40);
		nvgFillColor(args.vg, base);
		nvgFill(args.vg);
		if (lit) {
			NVGcolor lc = rgb(c);
			lc.a = clamp(l, 0.15f, 1.f);
			nvgFillColor(args.vg, lc);
			nvgFill(args.vg);
		}
		nvgStrokeWidth(args.vg, 1);
		nvgStrokeColor(args.vg, nvgRGB(0x60, 0x60, 0x66));
		nvgStroke(args.vg);

		if (isPad) {
			char num[12];
			snprintf(num, sizeof num, "%d", padId + 1);
			nvgFillColor(args.vg, nvgRGB(0x6a, 0x6e, 0x72));
			nvgFontSize(args.vg, 7);
			nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
			nvgText(args.vg, 2, 1, num, NULL);
		}
		if (!isPad) {
			const char* label = kBtnNames[btnId];
			if (module && module->host.ok()) {
				const Frame& f = module->frameCache;
				char lab[9];
				memcpy(lab, f.labels[btnId], 8);
				lab[8] = 0;
				if (lab[0])
					label = lab;
			}
			nvgFillColor(args.vg, pressed ? nvgRGB(0x10, 0x10, 0x10) : nvgRGB(0xc8, 0xc8, 0xcc));
			nvgFontSize(args.vg, box.size.x >= 40 ? 10 : 8);
			nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			nvgText(args.vg, box.size.x / 2, box.size.y / 2 + 0.5f, label, NULL);
		}
	}
};

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Keyboard: the VIBE FM's 25 keys (VIBE_EV_KEY, id 0 = lowest C)
// ---------------------------------------------------------------------------

static const char* kSemiNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

struct VibeKeyboard : OpaqueWidget {
	VibeModule* module = nullptr;
	int heldKey = -1;
	Vec mousePos;

	VibeKeyboard() {
		box.size = Vec(390, 30);
	}

	static bool isBlack(int s) {
		int p = s % 12;
		return p == 1 || p == 3 || p == 6 || p == 8 || p == 10;
	}

	// geometry: white key w = 26; black key w = 18, centered on the border
	static Vec keyBox(int s) {
		int wi = 0;
		for (int i = 0; i < s; i++)
			if (!isBlack(i))
				wi++;
		if (!isBlack(s))
			return Vec(wi * 26.f, 0.f);
		return Vec(wi * 26.f - 9.f, 0.f);
	}

	int keyAt(Vec pos) {
		for (int s = 24; s >= 0; s--) {
			Vec p = keyBox(s);
			float w = isBlack(s) ? 18.f : 26.f;
			float h = isBlack(s) ? 19.f : 30.f;
			if (pos.x >= p.x && pos.x < p.x + w && pos.y >= p.y && pos.y < p.y + h)
				return s;
		}
		return -1;
	}

	void press(int s) {
		if (module)
			module->sendKey(s, true);
		heldKey = s;
	}

	void release() {
		if (heldKey >= 0 && module)
			module->sendKey(heldKey, false);
		heldKey = -1;
	}

	void onButton(const ButtonEvent& e) override {
		if (e.button == GLFW_MOUSE_BUTTON_LEFT) {
			if (e.action == GLFW_PRESS) {
				mousePos = e.pos;
				int s = keyAt(e.pos);
				if (s >= 0) {
					release();
					press(s);
					e.consume(this);
					return;
				}
			}
			else if (e.action == GLFW_RELEASE) {
				release();
				e.consume(this);
				return;
			}
		}
		OpaqueWidget::onButton(e);
	}

	void onDragMove(const DragMoveEvent& e) override {
		mousePos = mousePos.plus(e.mouseDelta);
		int s = keyAt(mousePos);
		if (s != heldKey) {
			release();
			if (s >= 0)
				press(s);
		}
		e.consume(this);
	}

	void onLeave(const LeaveEvent& e) override {
		release();
		OpaqueWidget::onLeave(e);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1 || !module) {
			OpaqueWidget::drawLayer(args, layer);
			return;
		}
		// whites
		for (int s = 0; s < 25; s++) {
			if (isBlack(s))
				continue;
			Vec p = keyBox(s);
			bool down = heldKey == s;
			nvgBeginPath(args.vg);
			nvgRect(args.vg, p.x, 0, 26, 30);
			nvgFillColor(args.vg, down ? nvgRGB(0x6e, 0xe7, 0xa8) : nvgRGB(0xe8, 0xe8, 0xea));
			nvgFill(args.vg);
			nvgStrokeWidth(args.vg, 1);
			nvgStrokeColor(args.vg, nvgRGB(0x55, 0x55, 0x58));
			nvgStroke(args.vg);
			int wi = 0;
			for (int i = 0; i < s; i++)
				if (!isBlack(i))
					wi++;
			if (s % 12 == 0) {
				char lab[16];
				snprintf(lab, sizeof lab, "C +%d", s);
				nvgFillColor(args.vg, nvgRGB(0x80, 0x80, 0x84));
				nvgFontSize(args.vg, 7);
				nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
				nvgText(args.vg, p.x + 13, 29, lab, NULL);
			}
			else {
				nvgFillColor(args.vg, nvgRGB(0xa0, 0xa0, 0xa4));
				nvgFontSize(args.vg, 7);
				nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
				nvgText(args.vg, p.x + 13, 29, kSemiNames[s % 12], NULL);
			}
		}
		// blacks
		for (int s = 0; s < 25; s++) {
			if (!isBlack(s))
				continue;
			Vec p = keyBox(s);
			bool down = heldKey == s;
			nvgBeginPath(args.vg);
			nvgRect(args.vg, p.x, 0, 18, 19);
			nvgFillColor(args.vg, down ? nvgRGB(0x4a, 0xc4, 0x86) : nvgRGB(0x22, 0x22, 0x26));
			nvgFill(args.vg);
			nvgStrokeWidth(args.vg, 1);
			nvgStrokeColor(args.vg, nvgRGB(0x0e, 0x0e, 0x10));
			nvgStroke(args.vg);
		}
	}
};

// ModuleWidget
// ---------------------------------------------------------------------------

struct VibeWidget : ModuleWidget {
	VibeModule* module;
	VibeDisplay* display = nullptr;
	std::vector<VibeKey*> navKeys;
	bool navShown = false;

	VibeWidget(VibeModule* m) : module(m) {
		setModule(m);
		box.size = Vec(RACK_GRID_WIDTH * 40, RACK_GRID_HEIGHT);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Vibe.svg")));

		{
			VibeDisplay* d = createWidget<VibeDisplay>(Vec(10, 20));
			d->module = m;
			addChild(d);
			display = d;
		}

		// F1-F6: soft keys right under the display (captions come from the firmware)
		for (int i = 0; i < 6; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 66, 289), m, VibeModule::BTN_F1_PARAM + i);
			b->module = m;
			b->btnId = kBtnF1 + i;
			b->box.size = Vec(60, 16);
			addParam(b);
		}

		// row: SHIFT (latching) OCT- OCT+ HOME, plus ENTER RETURN LEFT MENU RIGHT
		// (hidden by default: most firmwares never use them)
		static const int row2[9] = {kBtnShift, kBtnOctDown, kBtnOctUp, kBtnEnter, kBtnReturn, kBtnHome, kBtnLeft, kBtnMenu, kBtnRight};
		for (int i = 0; i < 9; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 38, 309), m, VibeModule::BTN_F1_PARAM + (row2[i] - kBtnF1));
			b->module = m;
			b->btnId = row2[i];
			b->box.size = Vec(34, 16);
			if (row2[i] == kBtnShift)
				b->latch = true;
			if (row2[i] == kBtnEnter || row2[i] == kBtnReturn || row2[i] == kBtnLeft || row2[i] == kBtnMenu || row2[i] == kBtnRight) {
				navKeys.push_back(b);
				b->setVisible(m && m->showNavKeys);
			}
			addParam(b);
		}
		navShown = m && m->showNavKeys;

		// row: K1-K6 REC STOP PLAY DATA
		static const int row3[10] = {kBtnK1, kBtnK2, kBtnK3, kBtnK4, kBtnK5, kBtnK6, kBtnRec, kBtnStop, kBtnPlay, kBtnDataPush};
		for (int i = 0; i < 10; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 34, 329), m, VibeModule::BTN_F1_PARAM + (row3[i] - kBtnF1));
			b->module = m;
			b->btnId = row3[i];
			b->box.size = Vec(32, 16);
			addParam(b);
		}

		// keyboard: the 25 VIBE FM keys, played with the mouse
		{
			VibeKeyboard* kb = createWidget<VibeKeyboard>(Vec(10, 349));
			kb->module = m;
			addChild(kb);
		}

		// encoders: E1-E4 column right of the display, A / B / DATA row below
		for (int i = 0; i < 4; i++) {
			VibeEncoder* e = createWidget<VibeEncoder>(Vec(470 - 17, 45 + i * 45 - 17));
			e->module = m;
			e->encId = i;
			addChild(e);
		}
		{
			const float xs[3] = {436.f, 486.f, 536.f};
			for (int i = 0; i < 3; i++) {
				VibeEncoder* e = createWidget<VibeEncoder>(Vec(xs[i] - 17, 220 - 17));
				e->module = m;
				e->encId = 4 + i;
				addChild(e);
			}
		}

		// jacks: inputs left column, V/OCT + gate middle, outputs right column
		addInput(createInputCentered<PJ301MPort>(Vec(430, 254), m, VibeModule::INL_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(430, 278), m, VibeModule::INR_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(430, 302), m, VibeModule::PEDAL_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(430, 326), m, VibeModule::SYNC_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(430, 350), m, VibeModule::MIDI_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(478, 254), m, VibeModule::VOCT_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(478, 278), m, VibeModule::GATE_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(526, 254), m, VibeModule::OUTL_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(526, 278), m, VibeModule::OUTR_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(526, 302), m, VibeModule::CV_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(526, 326), m, VibeModule::GATE_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(526, 350), m, VibeModule::MIDI_OUTPUT));
	}

	void step() override {
		bool show = module && module->showNavKeys;
		if (show != navShown) {
			for (VibeKey* b : navKeys)
				b->setVisible(show);
			navShown = show;
		}
		ModuleWidget::step();
	}

	void draw(const DrawArgs& args) override {
		// pull the latest frame into the module's cache for the small widgets
		if (module)
			module->host.copyFrame(&module->frameCache);
		ModuleWidget::draw(args);
	}

	void drawLabels(const DrawArgs& args) {
		// brand + firmware id
		nvgFillColor(args.vg, nvgRGB(0xe0, 0xe0, 0xe4));
		nvgFontSize(args.vg, 14);
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		nvgText(args.vg, 24, 15, "rsmus audio", NULL);
		nvgFillColor(args.vg, nvgRGB(0x80, 0x84, 0x88));
		nvgFontSize(args.vg, 10);
		if (module && module->host.ok())
			nvgText(args.vg, 130, 15, module->host.firmwareId().c_str(), NULL);

		// encoder labels: the firmware's Link names (SDK 24) when it says them,
		// otherwise the static hardware names
		bool hasLink = false;
		char page[21] = {0};
		char encNames[kEncCount][13] = {{0}};
		char encValues[kEncCount][13] = {{0}};
		if (module && module->host.ok()) {
			const Frame& f = module->frameCache;
			memcpy(page, f.linkPage, 20);
			for (int i = 0; i < kEncCount; i++) {
				memcpy(encNames[i], f.linkName[i], 12);
				memcpy(encValues[i], f.linkValue[i], 12);
				if (encNames[i][0])
					hasLink = true;
			}
		}

		if (page[0]) {
			nvgFillColor(args.vg, nvgRGB(0x6e, 0xe7, 0xa8));
			nvgFontSize(args.vg, 9);
			nvgTextAlign(args.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
			nvgText(args.vg, 446, 23, page, NULL);
		}

		nvgFontSize(args.vg, 9);
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		static const char* kStaticE[4] = {"E1", "E2", "E3", "E4"};
		for (int i = 0; i < 4; i++) {
			float y = 45 + i * 45;
			if (hasLink && encNames[i][0]) {
				nvgFillColor(args.vg, nvgRGB(0xb8, 0xbc, 0xc0));
				nvgText(args.vg, 494, y - 8, encNames[i], NULL);
				nvgFillColor(args.vg, nvgRGB(0x6e, 0xe7, 0xa8));
				nvgText(args.vg, 494, y + 9, encValues[i], NULL);
			}
			else {
				nvgFillColor(args.vg, nvgRGB(0x90, 0x94, 0x98));
				nvgTextAlign(args.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
				nvgText(args.vg, 440, y, kStaticE[i], NULL);
				nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
			}
		}
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		static const float abx[3] = {436.f, 486.f, 536.f};
		static const char* kStaticABD[3] = {"A", "B", "DATA"};
		for (int i = 0; i < 3; i++) {
			if (hasLink && encNames[4 + i][0]) {
				char line[24];
				snprintf(line, sizeof line, "%.10s %.5s", encNames[4 + i], encValues[4 + i]);
				nvgFillColor(args.vg, nvgRGB(0xb8, 0xbc, 0xc0));
				nvgFontSize(args.vg, 8);
				nvgText(args.vg, abx[i], 197, line, NULL);
			}
			else {
				nvgFillColor(args.vg, nvgRGB(0x90, 0x94, 0x98));
				nvgFontSize(args.vg, 9);
				nvgText(args.vg, abx[i], 199, kStaticABD[i], NULL);
			}
		}

		// jack labels
		nvgFillColor(args.vg, nvgRGB(0x90, 0x94, 0x98));
		nvgFontSize(args.vg, 8);
		nvgTextAlign(args.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
		const char* inNames[5] = {"IN L", "IN R", "PEDAL", "SYNC", "MIDI IN"};
		for (int i = 0; i < 5; i++)
			nvgText(args.vg, 414, 254 + i * 24, inNames[i], NULL);
		nvgFontSize(args.vg, 7);
		nvgText(args.vg, 462, 254, "V/OCT", NULL);
		nvgText(args.vg, 462, 278, "GATE", NULL);
		nvgFontSize(args.vg, 8);
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		const char* outNames[5] = {"OUT L", "OUT R", "CV", "GATE", "MIDI OUT"};
		for (int i = 0; i < 5; i++)
			nvgText(args.vg, 540, 254 + i * 24, outNames[i], NULL);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		ModuleWidget::drawLayer(args, layer);
		// Draw labels only for a real module; the browser preview (module == NULL)
		// must not run any custom drawing code.
		if (layer == 1 && module)
			drawLabels(args);
	}

	void appendContextMenu(Menu* menu) override {
		VibeModule* m = dynamic_cast<VibeModule*>(this->module);
		if (!m)
			return;

		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Firmware"));

		menu->addChild(createMenuItem("Load firmware (.wasm / .zip)...", "", [m]() {
			osdialog_filters* filters = osdialog_filters_parse("VIBE FM firmware:wasm:zip");
			DEFER({osdialog_filters_free(filters);});
			char* path = osdialog_file(OSDIALOG_OPEN, nullptr, nullptr, filters);
			if (!path)
				return;
			DEFER({free(path);});
			m->loadFirmware(path);
		}));

		if (m->host.ok()) {
			menu->addChild(createMenuItem("Restart firmware", "", [m]() {
				std::string p = m->firmwarePath;
				m->loadFirmware(p);
			}));
		}

		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Media (samples & songs)"));
		menu->addChild(createMenuItem("Choose media folder...", "", [m]() {
			char* path = osdialog_file(OSDIALOG_OPEN_DIR, nullptr, nullptr, nullptr);
			if (!path)
				return;
			DEFER({free(path);});
			m->setMediaFolder(path);
		}));
		if (!m->getMediaFolder().empty())
			menu->addChild(createMenuLabel(("  " + m->getMediaFolder()).c_str()));

		menu->addChild(new MenuSeparator);
		menu->addChild(createBoolMenuItem("Show navigation buttons (ENTER RETURN LEFT MENU RIGHT)", "",
			[m]() { return m->showNavKeys; },
			[m](bool show) { m->showNavKeys = show; }));
	}
};

} // namespace vibe

Model* modelVibe = createModel<vibe::VibeModule, vibe::VibeWidget>("VibeFM");
