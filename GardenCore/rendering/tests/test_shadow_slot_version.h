/**************************************************************************/
/*  test_shadow_slot_version.h                                            */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "tests/test_macros.h"

#ifdef RD_ENABLED

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"

namespace TestShadowSlotVersion {

int redraws_without_better_slot(int p_frames, int p_change_every, bool p_store_version) {
	uint64_t slot_version = 1;
	uint64_t light_version = 1;
	int redraws = 0;
	for (int frame = 0; frame < p_frames; frame++) {
		if (p_change_every > 0 && frame % p_change_every == 0) {
			light_version++;
		}
		redraws += RendererRD::LightStorage::shadow_slot_needs_redraw(slot_version, light_version, p_store_version) ? 1 : 0;
	}
	return redraws;
}

TEST_CASE("[ShadowSlot] A light that finds no better place redraws once per change") {
	CHECK(redraws_without_better_slot(60, 0, true) == 0);
	CHECK(redraws_without_better_slot(60, 60, true) == 1);
	CHECK(redraws_without_better_slot(60, 20, true) == 3);
	CHECK(redraws_without_better_slot(60, 1, true) == 60);
	CHECK(GLOBAL_GET("rendering/lights_and_shadows/positional_shadow/redraw_once_without_better_slot"));
}

TEST_CASE("[ShadowSlot] Without storing the version one change redraws in every frame") {
	CHECK(redraws_without_better_slot(60, 60, false) == 60);
}

} // namespace TestShadowSlotVersion

#endif
