/*
 * VibeWidget.cpp – panel, display, encoders, buttons, pads, context menu.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "VibeModule.hpp"
#include "osdialog.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace vibe {

static NVGcolor rgb(uint32_t c) {
	return nvgRGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
}

static const char* kBtnNames[kBtnCount] = {
	"SEQ", "GLO", "SAVE", "ALGO-", "ALGO+", "F6",
	"SHIFT", "OCT-", "OCT+", "ENTER",
	"FX", "SEL", "ENV", "LFO", "ARP", "EDIT",
	"RETURN", "HOME", "LEFT", "MENU", "RIGHT",
	"REC", "STOP", "PLAY", "DATA",
};

// row 2: SHIFT OCT- OCT+ HOME, plus the (default hidden) nav keys
// ENTER RETURN MENU; LEFT/RIGHT sit in the transport row (row 3)
static const int kRow2[7] = {kBtnShift, kBtnOctDown, kBtnOctUp, kBtnEnter, kBtnReturn, kBtnHome, kBtnMenu};

// transport row: LEFT REC STOP PLAY RIGHT (like the VSTi UI)
static const int kRow3[11] = {kBtnK1, kBtnK2, kBtnK3, kBtnK4, kBtnK5, kBtnK6, kBtnLeft, kBtnRec, kBtnStop, kBtnPlay, kBtnRight};

// color keys: muted fills matching the VSTi UI (FX blue, SEL olive,
// ENV green, LFO blue, ARP maroon, EDIT purple)
static const uint32_t kKColor[6] = {0x4e6f92, 0x6e6f4e, 0x3f7a52, 0x50659a, 0x7a4444, 0x5c4a6e};

// jack geometry: three columns centered under the SELECT / B / DATA
// knobs, four ports each, labels centered above every port
static const float kJackX[3] = {436.f, 486.f, 536.f};
static const float kJackY[4] = {260.f, 294.f, 328.f, 362.f};

// the three wheels left to right: SELECT / B / DATA, like the VSTi. The
// converted FM-1 firmwares' shim maps VE_A = SELECT, VE_B = B (algorithm)
// and VE_DATA = DATA (presets; SHIFT: SELECT), and the load-time check
// (VibeModule::verifyControls) confirms the firmware's param list says so;
// a native VIBE firmware gets the honest A / B / DATA instead
static const int kEncAtPos[3] = {4, 5, 6};

// light plates behind the four audio ports (IN L/R, OUT L/R) so they
// read clearly; drawn under all controls, never eats a mouse click
struct VibePortHighlight : TransparentWidget {
	void draw(const DrawArgs& args) override {
		for (int c = 0; c < 3; c += 2) {
			nvgBeginPath(args.vg);
			nvgRoundedRect(args.vg, kJackX[c] - 22, kJackY[2] - 21, 44, 68, 7);
			nvgFillColor(args.vg, nvgRGB(0xd4, 0xd6, 0xda));
			nvgFill(args.vg);
			nvgStrokeWidth(args.vg, 1);
			nvgStrokeColor(args.vg, nvgRGB(0xb6, 0xb8, 0xbc));
			nvgStroke(args.vg);
		}
	}
};

static NVGcolor dim(NVGcolor c, float f) {
	c.r *= f;
	c.g *= f;
	c.b *= f;
	return c;
}

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------

struct VibeDisplay : OpaqueWidget {
	VibeModule* module = nullptr;
	Frame frame;
	std::vector<uint32_t> rgba;
	int nvgImg = -1;
	int nvgImgH = 0;   // source height the image was built from (282 crops the soft-key bar)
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
		// with the soft-key bar moved onto the F1–F6 buttons the box is the
		// shorter one; then draw only the firmware's 282 content rows
		int srcH = box.size.y < 250.f ? 282 : kDisplayH;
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
			nvgImg = nvgCreateImageRGBA(args.vg, kDisplayW, srcH, 0, (const unsigned char*)rgba.data());
			nvgImgH = srcH;
		}
		else if (nvgImg >= 0 && nvgImgH != srcH) {
			nvgDeleteImage(args.vg, nvgImg);
			nvgImg = nvgCreateImageRGBA(args.vg, kDisplayW, srcH, 0, (const unsigned char*)rgba.data());
			nvgImgH = srcH;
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
		// match the drawn source height (282 rows with the soft-key bar cropped)
		float srcH = box.size.y < 250.f ? 282.f : (float)kDisplayH;
		float x = math::rescale(pos.x, 2.f, box.size.x - 2.f, 0.f, (float)kDisplayW);
		float y = math::rescale(pos.y, 2.f, box.size.y - 2.f, 0.f, srcH);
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
	ui::Tooltip* tooltip = NULL;

	VibeKey() {}

	~VibeKey() {
		if (tooltip) {
			APP->scene->removeChild(tooltip);
			delete tooltip;
		}
	}

	// hover popup: what the key does, named by the firmware when it says so
	std::string tooltipText() {
		if (isPad)
			return "Pad " + std::to_string(padId + 1);
		std::string t = kBtnNames[btnId];
		if (module && module->host.ok()) {
			const Frame& f = module->frameCache;
			char lab[9];
			memcpy(lab, f.labels[btnId], 8);
			lab[8] = 0;
			bool hasText = false;
			for (char* s = lab; *s; s++)
				if (*s > ' ' && *s < 127) {
					hasText = true;
					break;
				}
			if (hasText)
				return t + " = " + lab + "   (function named by the firmware)";
		}
		return t + "   (no function name from firmware)";
	}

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

	void onEnter(const EnterEvent& e) override {
		// skip ParamWidget::onEnter (its value tooltip); show the key's
		// function instead
		if (rack::settings::tooltips && !isPad && !tooltip) {
			tooltip = new ui::Tooltip;
			APP->scene->addChild(tooltip);
		}
	}

	void onLeave(const LeaveEvent& e) override {
		if (tooltip) {
			APP->scene->removeChild(tooltip);
			delete tooltip;
			tooltip = NULL;
		}
	}

	void step() override {
		if (tooltip)
			tooltip->text = tooltipText();
		ParamWidget::step();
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
		if (!isPad && btnId >= kBtnK1 && btnId <= kBtnK6) {
			// the color keys wear their color like the VSTi UI
			base = pressed ? rgb(kKColor[btnId - kBtnK1]) : dim(rgb(kKColor[btnId - kBtnK1]), 0.55f);
		}
		nvgFillColor(args.vg, base);
		nvgFill(args.vg);
		NVGcolor eff = base;
		if (lit) {
			NVGcolor lc = rgb(c);
			float a = clamp(l, 0.15f, 1.f);
			// REC arms dimly in some firmwares (OberVave reports 0.2): the
			// record state must always read as a strong red
			if (btnId == kBtnRec && l > 0.15f)
				a = a < 0.85f ? 0.85f : a;
			lc.a = a;
			nvgFillColor(args.vg, lc);
			nvgFill(args.vg);
			eff.r = base.r * (1.f - a) + lc.r * a;
			eff.g = base.g * (1.f - a) + lc.g * a;
			eff.b = base.b * (1.f - a) + lc.b * a;
		}
		// the label must read on whatever the surface now is: dark text on a
		// bright fill, light text on a dark one (lit LEDs included)
		float effLum = 0.2126f * eff.r + 0.7152f * eff.g + 0.0722f * eff.b;
		NVGcolor labelCol = effLum > 0.45f ? nvgRGB(0x10, 0x10, 0x10) : nvgRGB(0xe8, 0xe8, 0xea);
		if (!pressed && !lit && !isPad && btnId == kBtnRec)
			labelCol = nvgRGB(0xd0, 0x60, 0x60);
		if (!pressed && !lit && !isPad && btnId == kBtnPlay)
			labelCol = nvgRGB(0x40, 0xc0, 0x80);
		nvgStrokeWidth(args.vg, 1);
		nvgStrokeColor(args.vg, nvgRGB(0x60, 0x60, 0x66));
		nvgStroke(args.vg);

		if (isPad) {
			char num[12];
			snprintf(num, sizeof num, "%d", padId + 1);
			nvgFillColor(args.vg, effLum > 0.45f ? nvgRGB(0x10, 0x10, 0x10) : nvgRGB(0xa8, 0xac, 0xb0));
			nvgFontSize(args.vg, 7);
			nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
			nvgText(args.vg, 2, 1, num, NULL);
		}
		if (!isPad && btnId <= kBtnF6 && module && module->softkeyBarActive() && module->barNvg >= 0 && module->frameCache.valid) {
			// the firmware's own soft key: the slot's pixels from the display's
			// bottom bar (caption and on/off state included)
			float sc = box.size.x / (float)module->slotW[btnId];
			nvgBeginPath(args.vg);
			nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 5);
			NVGpaint p = nvgImagePattern(args.vg, -(float)module->slotX[btnId] * sc, 0, 480.f * sc, box.size.y, 0, module->barNvg, 1.0f);
			nvgFillPaint(args.vg, p);
			nvgFill(args.vg);
			nvgStrokeWidth(args.vg, 1);
			nvgStrokeColor(args.vg, nvgRGB(0x60, 0x60, 0x66));
			nvgStroke(args.vg);
			if (module->slotEmpty[btnId]) {
				nvgFillColor(args.vg, nvgRGB(0xc8, 0xc8, 0xcc));
				nvgFontSize(args.vg, 9);
				nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
				nvgText(args.vg, box.size.x / 2, box.size.y / 2 + 0.5f, kBtnNames[btnId], NULL);
			}
			return;
		}
		if (!isPad) {
			const char* label = kBtnNames[btnId];
			if (module && module->host.ok()) {
				const Frame& f = module->frameCache;
				char lab[9];
				memcpy(lab, f.labels[btnId], 8);
				lab[8] = 0;
				bool hasText = false;
				for (char* s = lab; *s; s++)
					if (*s > ' ' && *s < 127) {
						hasText = true;
						break;
					}
				if (hasText)
					label = lab;
			}
			nvgFillColor(args.vg, labelCol);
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
		box.size = Vec(360, 30);
	}

	static bool isBlack(int s) {
		int p = s % 12;
		return p == 1 || p == 3 || p == 6 || p == 8 || p == 10;
	}

	// geometry: white key w = 24; black key w = 16, centered on the border
	static Vec keyBox(int s) {
		int wi = 0;
		for (int i = 0; i < s; i++)
			if (!isBlack(i))
				wi++;
		if (!isBlack(s))
			return Vec(wi * 24.f, 0.f);
		return Vec(wi * 24.f - 8.f, 0.f);
	}

	int keyAt(Vec pos) {
		for (int s = 24; s >= 0; s--) {
			Vec p = keyBox(s);
			float w = isBlack(s) ? 16.f : 24.f;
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
			nvgRect(args.vg, p.x, 0, 24, 30);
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
				nvgText(args.vg, p.x + 12, 29, lab, NULL);
			}
			else {
				nvgFillColor(args.vg, nvgRGB(0xa0, 0xa0, 0xa4));
				nvgFontSize(args.vg, 7);
				nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
				nvgText(args.vg, p.x + 12, 29, kSemiNames[s % 12], NULL);
			}
		}
		// blacks
		for (int s = 0; s < 25; s++) {
			if (!isBlack(s))
				continue;
			Vec p = keyBox(s);
			bool down = heldKey == s;
			nvgBeginPath(args.vg);
			nvgRect(args.vg, p.x, 0, 16, 19);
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
	VibeKey* fKeys[6] = {};
	VibeKey* row2Keys[7] = {};
	VibeKey* row3Keys[11] = {};
	VibeKeyboard* keyboard = nullptr;
	std::vector<VibeKey*> navKeys;
	bool navShown = false;
	bool barLayout = false;   // layout matches softkeyBarActive()
	std::vector<uint32_t> barRgba;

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

		// the port plates must sit UNDER every control: added here, before
		// any button or encoder can cover them
		{
			VibePortHighlight* ph = createWidget<VibePortHighlight>(Vec(0, 0));
			ph->box.size = Vec(600, 380);
			addChild(ph);
		}

		// F1-F6: soft keys right under the display (captions come from the firmware)
		for (int i = 0; i < 6; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 62, 289), m, VibeModule::BTN_F1_PARAM + i);
			b->module = m;
			b->btnId = kBtnF1 + i;
			b->box.size = Vec(56, 16);
			fKeys[i] = b;
			addParam(b);
		}

		// row: SHIFT (latching) OCT- OCT+ HOME, plus ENTER RETURN MENU
		// (hidden by default: most firmwares never use them; layout() packs the
		// visible buttons gap-free)
		for (int i = 0; i < 7; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 41, 309), m, VibeModule::BTN_F1_PARAM + (kRow2[i] - kBtnF1));
			b->module = m;
			b->btnId = kRow2[i];
			b->box.size = Vec(35, 16);
			if (kRow2[i] == kBtnShift)
				b->latch = true;
			if (kRow2[i] == kBtnEnter || kRow2[i] == kBtnReturn || kRow2[i] == kBtnMenu) {
				navKeys.push_back(b);
				b->setVisible(m && m->showNavKeys);
			}
			row2Keys[i] = b;
			addParam(b);
		}
		navShown = m && m->showNavKeys;

		// row: the six color keys + transport LEFT REC STOP PLAY RIGHT (VSTi layout)
		for (int i = 0; i < 11; i++) {
			VibeKey* b = createParam<VibeKey>(Vec(10 + i * 33, 329), m, VibeModule::BTN_F1_PARAM + (kRow3[i] - kBtnF1));
			b->module = m;
			b->btnId = kRow3[i];
			b->box.size = Vec(31, 16);
			row3Keys[i] = b;
			addParam(b);
		}

		// keyboard: the 25 VIBE FM keys, played with the mouse
		{
			VibeKeyboard* kb = createWidget<VibeKeyboard>(Vec(10, 349));
			kb->module = m;
			keyboard = kb;
			addChild(kb);
		}

		layout();

		// encoders: K1-K4 column centered above the B wheel,
		// SELECT / B / DATA row below the display
		for (int i = 0; i < 4; i++) {
			VibeEncoder* e = createWidget<VibeEncoder>(Vec(486 - 17, 42 + i * 42 - 17));
			e->module = m;
			e->encId = i;
			addChild(e);
		}
		{
			const float xs[3] = {436.f, 486.f, 536.f};
			for (int i = 0; i < 3; i++) {
				VibeEncoder* e = createWidget<VibeEncoder>(Vec(xs[i] - 17, 220 - 17));
				e->module = m;
				e->encId = kEncAtPos[i];
				addChild(e);
			}
		}

		// jacks: three columns centered under the SELECT / B / DATA
		// knobs, four ports each, their labels sit centered above them
		addInput(createInputCentered<PJ301MPort>(Vec(kJackX[0], kJackY[0]), m, VibeModule::PEDAL_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(kJackX[0], kJackY[1]), m, VibeModule::SYNC_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(kJackX[0], kJackY[2]), m, VibeModule::INL_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(kJackX[0], kJackY[3]), m, VibeModule::INR_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(kJackX[1], kJackY[0]), m, VibeModule::VOCT_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(kJackX[1], kJackY[1]), m, VibeModule::GATE_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(kJackX[1], kJackY[2]), m, VibeModule::MIDI_INPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(kJackX[1], kJackY[3]), m, VibeModule::MIDI_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(kJackX[2], kJackY[0]), m, VibeModule::CV_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(kJackX[2], kJackY[1]), m, VibeModule::GATE_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(kJackX[2], kJackY[2]), m, VibeModule::OUTL_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(kJackX[2], kJackY[3]), m, VibeModule::OUTR_OUTPUT));
	}

	// two layouts: with the soft-key bar on the F1–F6 buttons the display is
	// shorter and the button rows sit higher
	void layout() {
		bool bar = module ? module->softkeyBarActive() : true;
		barLayout = bar;
		if (!display)
			return;
		float dispH = bar ? 400.f * 282.f / 480.f : 266.667f;   // 235 : 266.667
		display->box.size.y = dispH;
		float fy = 20 + dispH + 2;
		float fh = bar ? 28.f : 16.f;
		for (int i = 0; i < 6; i++) {
			fKeys[i]->box.pos = Vec(10 + i * 66, fy);
			fKeys[i]->box.size = Vec(60, fh);
		}
		float y2 = fy + fh + 4;
		// row 2 gap-free: without the nav keys the four visible buttons spread
		// over the full row, with them all seven pack tightly
		bool nav = module && module->showNavKeys;
		float w2 = nav ? 47.f : 87.f;
		float p2 = nav ? 53.f : 93.f;
		int vis = 0;
		for (int i = 0; i < 7; i++) {
			bool isNav = kRow2[i] == kBtnEnter || kRow2[i] == kBtnReturn || kRow2[i] == kBtnMenu;
			bool show = nav || !isNav;
			row2Keys[i]->box.size = Vec(w2, 16);
			row2Keys[i]->box.pos = show ? Vec(10 + vis * p2, y2) : Vec(1000.f, y2);
			if (show)
				vis++;
		}
		float y3 = y2 + 20;
		for (int i = 0; i < 11; i++) {
			row3Keys[i]->box.pos = Vec(10 + i * 33, y3);
			row3Keys[i]->box.size = Vec(31, 16);
		}
		keyboard->box.pos = Vec(10, y3 + (bar ? 36.f : 20.f));
	}

	void step() override {
		bool show = module && module->showNavKeys;
		if (show != navShown) {
			for (VibeKey* b : navKeys)
				b->setVisible(show);
			navShown = show;
		}
		bool bar = module ? module->softkeyBarActive() : true;
		if (bar != barLayout)
			layout();
		ModuleWidget::step();
	}

	void draw(const DrawArgs& args) override {
		// pull the latest frame into the module's cache for the small widgets
		if (module) {
			module->host.copyFrame(&module->frameCache);
			updateSoftkeyBar(args.vg);
		}
		ModuleWidget::draw(args);
	}

	// the display's bottom bar (480 x 38) as one image for the F1–F6 buttons
	void updateSoftkeyBar(NVGcontext* vg) {
		const Frame& f = module->frameCache;
		// in auto mode decide whether the strip is a soft-key bar at all —
		// run before the early return so the detection also runs while the
		// bar is not shown. The verdict is never sticky: a page whose bottom
		// strip is ordinary content (parameter rows, splash screens) must
		// not lock the plugin into bar mode, and a real bar that only shows
		// up once a page is up must still be found. The display seq only
		// ticks when the firmware redraws (~26/s), so the check is
		// throttled in wall time; hysteresis on both sides keeps a single
		// odd frame from flipping the layout.
		if (module->softkeyBarMode == 0 && f.valid && f.seq >= 6) {
			double now = rack::system::getTime();
			if (now - module->barCheckTime >= 1.0) {
				module->barCheckTime = now;
				bool bar = detectSoftkeyBar(f, module->slotX, module->slotW);
				int streak = module->barStreak;
				streak = bar ? (streak > 0 ? streak + 1 : 1)
					: (streak < 0 ? streak - 1 : -1);
				module->barStreak = streak;
				if (streak >= 2)
					module->barDetected = 1;
				else if (module->barDetected == 1 ? streak <= -3 : streak <= -2)
					module->barDetected = 0;
			}
		}
		if (!module->softkeyBarActive() || !f.valid || f.seq == module->barVersion) {
			if (!module->softkeyBarActive() && module->barNvg >= 0) {
				nvgDeleteImage(vg, module->barNvg);
				module->barNvg = -1;
			}
			return;
		}
		module->barVersion = f.seq;
		const int barY = kDisplayH - 38;
		barRgba.resize(kDisplayW * 38);
		for (int y = 0; y < 38; y++) {
			for (int x = 0; x < kDisplayW; x++) {
				uint16_t px = f.fb[(barY + y) * kDisplayW + x];
				uint8_t r = (((px >> 11) & 0x1F) << 3) | (((px >> 11) & 0x1F) >> 2);
				uint8_t g = (((px >> 5) & 0x3F) << 2) | (((px >> 5) & 0x3F) >> 4);
				uint8_t b = ((px & 0x1F) << 3) | ((px & 0x1F) >> 2);
				barRgba[y * kDisplayW + x] = 0xFF000000u | (uint32_t(b) << 16) | (uint32_t(g) << 8) | r;
			}
		}
		for (int i = 0; i < 6; i++) {
			// a slot the firmware left captionless gets the static name
			int mn = 255 * 3, mx = 0;
			for (int y = 0; y < 38; y++)
				for (int x = module->slotX[i]; x < module->slotX[i] + module->slotW[i]; x++) {
					uint32_t px = barRgba[y * kDisplayW + x];
					int sum = (px & 0xFF) + ((px >> 8) & 0xFF) + ((px >> 16) & 0xFF);
					if (sum < mn)
						mn = sum;
					if (sum > mx)
						mx = sum;
				}
			module->slotEmpty[i] = mx - mn < 60;
		}
		if (module->barNvg >= 0)
			nvgDeleteImage(vg, module->barNvg);
		module->barNvg = nvgCreateImageRGBA(vg, kDisplayW, 38, 0, (const unsigned char*)barRgba.data());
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
			nvgText(args.vg, 130, 15, module->host.firmwareName().c_str(), NULL);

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

		nvgFontSize(args.vg, 8);
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		static const char* kStaticE[4] = {"K1", "K2", "K3", "K4"};
		for (int i = 0; i < 4; i++) {
			float y = 42 + i * 42;
			if (hasLink && encNames[i][0]) {
				nvgFillColor(args.vg, nvgRGB(0xb8, 0xbc, 0xc0));
				nvgText(args.vg, 509, y - 6, encNames[i], NULL);
				nvgFillColor(args.vg, nvgRGB(0x6e, 0xe7, 0xa8));
				nvgText(args.vg, 509, y + 8, encValues[i], NULL);
			}
			else {
				nvgFillColor(args.vg, nvgRGB(0xa2, 0xa6, 0xaa));
				nvgText(args.vg, 509, y, kStaticE[i], NULL);
			}
		}
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		static const float abx[3] = {436.f, 486.f, 536.f};
		static const char* kAbdFm1[3] = {"SELECT", "B", "DATA"};
		static const char* kAbdVibe[3] = {"A", "B", "DATA"};
		const char* const* abd = module && module->fm1Controls ? kAbdFm1 : kAbdVibe;
		for (int i = 0; i < 3; i++) {
			int enc = kEncAtPos[i];
			if (hasLink && encNames[enc][0]) {
				// name above the knob, value as a badge inside it (the knob
				// spacing is too tight for longer lines)
				nvgFillColor(args.vg, nvgRGB(0xb8, 0xbc, 0xc0));
				nvgFontSize(args.vg, 7);
				nvgText(args.vg, abx[i], 197, encNames[enc], NULL);
				if (encValues[enc][0]) {
					float tw = nvgTextBounds(args.vg, 0, 0, encValues[enc], NULL, NULL);
					NVGcolor bg = nvgRGB(0x14, 0x14, 0x16);
					bg.a = 0.85f;
					nvgBeginPath(args.vg);
					nvgRoundedRect(args.vg, abx[i] - tw / 2 - 3, 214, tw + 6, 12, 3);
					nvgFillColor(args.vg, bg);
					nvgFill(args.vg);
					nvgFillColor(args.vg, nvgRGB(0x6e, 0xe7, 0xa8));
					nvgText(args.vg, abx[i], 220, encValues[enc], NULL);
				}
			}
			else {
				nvgFillColor(args.vg, nvgRGB(0xa2, 0xa6, 0xaa));
				nvgFontSize(args.vg, 9);
				nvgText(args.vg, abx[i], 199, abd[i], NULL);
			}
		}

		// jack names: centered just above each port, one column under each
		// knob; the four audio ports sit on light plates, so their names
		// are dark, the rest keep the light gray
		nvgFontSize(args.vg, 7);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		static const char* jackNames[3][4] = {
			{"PEDAL", "SYNC", "IN L", "IN R"},
			{"V/OCT", "GATE", "MIDI IN", "MIDI OUT"},
			{"CV", "GATE", "OUT L", "OUT R"},
		};
		for (int c = 0; c < 3; c++) {
			for (int r = 0; r < 4; r++) {
				bool onPlate = r >= 2 && c != 1;
				nvgFillColor(args.vg, onPlate ? nvgRGB(0x2e, 0x30, 0x34) : nvgRGB(0xa2, 0xa6, 0xaa));
				nvgText(args.vg, kJackX[c], kJackY[r] - 15, jackNames[c][r], NULL);
			}
		}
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

		// the firmware self-test: what it declares about itself and its keys.
		// Read-only on purpose - pressing keys remotely could trigger SAVE.
		if (m->host.ok()) {
			const Frame& f = m->frameCache;
			menu->addChild(new MenuSeparator);
			menu->addChild(createMenuLabel("Firmware check"));
			menu->addChild(createMenuLabel("Name: " + m->host.firmwareName()));
			menu->addChild(createMenuLabel(f.valid ? "Display frames: OK" : "Display frames: none"));
			std::string named, unnamed;
			for (int i = 0; i < kBtnCount; i++) {
				char lab[9];
				memcpy(lab, f.labels[i], 8);
				lab[8] = 0;
				bool hasText = false;
				for (char* s = lab; *s; s++)
					if (*s > ' ' && *s < 127) {
						hasText = true;
						break;
					}
				if (hasText)
					named += (named.empty() ? "" : ", ") + std::string(kBtnNames[i]) + "=" + lab;
				else
					unnamed += (unnamed.empty() ? "" : ", ") + std::string(kBtnNames[i]);
			}
			if (named.empty())
				named = "none";
			if (unnamed.empty())
				unnamed = "none";
			menu->addChild(createMenuLabel("Key functions: " + named));
			menu->addChild(createMenuLabel("Unnamed keys: " + unnamed));
			menu->addChild(createMenuLabel("Hover a key to see its function"));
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
		menu->addChild(createMenuLabel("Soft-key bar on F1-F6"));
		static const char* barModes[3] = {"Auto (detect in the display)", "Always on", "Off (full display)"};
		for (int i = 0; i < 3; i++) {
			int mode = i;
			std::string label = (m->softkeyBarMode == mode ? std::string("• ") : std::string("  ")) + barModes[i];
			menu->addChild(createMenuItem(label, "", [m, mode]() {
				m->softkeyBarMode = mode;
			}));
		}
		menu->addChild(createBoolMenuItem("Show navigation buttons (ENTER RETURN LEFT MENU RIGHT)", "",
			[m]() { return m->showNavKeys; },
			[m](bool show) { m->showNavKeys = show; }));
	}
};

} // namespace vibe

Model* modelVibe = createModel<vibe::VibeModule, vibe::VibeWidget>("VibeFM");
