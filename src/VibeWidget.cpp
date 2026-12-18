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
		if (nvgImg >= 0)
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

	void onDragStart(const DragStartEvent& e) override {
		acc = 0;
		ParamWidget::onDragStart(e);
	}

	void onDragMove(const DragMoveEvent& e) override {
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
		if (layer != 1) {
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
				getParamQuantity()->setValue(1.f);
				e.consume(this);
				return;
			}
			else if (e.action == GLFW_RELEASE) {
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
		if (layer != 1) {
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
			nvgFontSize(args.vg, box.size.x >= 40 ? 10 : 7);
			nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
			nvgText(args.vg, box.size.x / 2, box.size.y / 2 + 0.5f, label, NULL);
		}
	}
};

// ---------------------------------------------------------------------------
// ModuleWidget
// ---------------------------------------------------------------------------

struct VibeWidget : ModuleWidget {
	VibeModule* module;
	VibeDisplay* display = nullptr;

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

		// F1-F6 under the display
		for (int i = 0; i < 6; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 32, 290), m, VibeModule::BTN_F1_PARAM + i);
			b->module = m;
			b->btnId = kBtnF1 + i;
			b->box.size = Vec(28, 16);
			addParam(b);
		}

		// encoders: E1-E4 column, A / B / DATA row (no overlap with the column)
		for (int i = 0; i < 4; i++) {
			VibeEncoder* e = createWidget<VibeEncoder>(Vec(502 - 17, 166 + i * 44 - 17));
			e->module = m;
			e->encId = i;
			addChild(e);
		}
		{
			const float xs[3] = {452.f, 502.f, 552.f};
			for (int i = 0; i < 3; i++) {
				VibeEncoder* e = createWidget<VibeEncoder>(Vec(xs[i] - 17, 348 - 17));
				e->module = m;
				e->encId = 4 + i;
				addChild(e);
			}
		}

		// pads 4x4
		for (int p = 0; p < 16; p++) {
			int col = p % 4, row = p / 4;
			VibeKey* k = createParam<VibeKey>(Vec(428 + col * 36, 20 + row * 36), m, VibeModule::PAD_1_PARAM + p);
			k->module = m;
			k->isPad = true;
			k->padId = p;
			k->box.size = Vec(30, 30);
			addParam(k);
		}

		// left button block (x <= 196, so the jacks keep their own area)
		static const int row1a[5] = {kBtnShift, kBtnOctDown, kBtnOctUp, kBtnEnter, kBtnReturn};
		for (int i = 0; i < 5; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 38, 310), m, VibeModule::BTN_F1_PARAM + (row1a[i] - kBtnF1));
			b->module = m;
			b->btnId = row1a[i];
			b->box.size = Vec(34, 16);
			addParam(b);
		}
		static const int row1b[4] = {kBtnHome, kBtnLeft, kBtnMenu, kBtnRight};
		for (int i = 0; i < 4; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 38, 334), m, VibeModule::BTN_F1_PARAM + (row1b[i] - kBtnF1));
			b->module = m;
			b->btnId = row1b[i];
			b->box.size = Vec(34, 16);
			addParam(b);
		}
		static const int row2[4] = {kBtnRec, kBtnStop, kBtnPlay, kBtnDataPush};
		for (int i = 0; i < 4; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 38, 358), m, VibeModule::BTN_F1_PARAM + (row2[i] - kBtnF1));
			b->module = m;
			b->btnId = row2[i];
			b->box.size = Vec(34, 16);
			addParam(b);
		}

		// jacks: inputs on top row, outputs below, SYNC for clock sync
		addInput(createInputCentered<PJ301MPort>(Vec(225, 330), m, VibeModule::INL_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(258, 330), m, VibeModule::INR_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(291, 330), m, VibeModule::PEDAL_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(324, 330), m, VibeModule::SYNC_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(357, 330), m, VibeModule::MIDI_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(225, 364), m, VibeModule::OUTL_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(258, 364), m, VibeModule::OUTR_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(291, 364), m, VibeModule::CV_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(324, 364), m, VibeModule::GATE_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(357, 364), m, VibeModule::MIDI_OUTPUT));
	}

	void draw(const DrawArgs& args) override {
		{
			// pull the latest frame into the module's cache for the small widgets
			if (module)
				module->host.copyFrame(&module->frameCache);

			// loaded firmware id next to the brand (panel SVG has the rest)
			if (module && module->host.ok()) {
				nvgFillColor(args.vg, nvgRGB(0x80, 0x84, 0x88));
				nvgFontSize(args.vg, 10);
				nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
				nvgText(args.vg, 175, 11, module->host.firmwareId().c_str(), NULL);
			}
		}
		ModuleWidget::draw(args);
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
	}
};

} // namespace vibe

Model* modelVibe = createModel<vibe::VibeModule, vibe::VibeWidget>("VibeFM");
