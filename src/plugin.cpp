/*
 * VibeFM – run M-VAVE FM-1 / VIBE FM firmwares (WebAssembly) as a VCV Rack module.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "VibePlugin.hpp"

Plugin* pluginInstance;

void init(Plugin* p) {
	pluginInstance = p;
	p->addModel(modelVibe);
}
