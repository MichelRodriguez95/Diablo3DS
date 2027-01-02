#pragma once

#ifdef USE_SDL3
#include <SDL3/SDL_events.h>
#else
#include <SDL.h>
#endif

#ifdef __3DS__
#include "platform/ctr/system.h"
#endif

#include "controls/controller.h"
#include "controls/controller_motion.h"
#if defined(__3DS__) && defined(USE_SDL1)
#include "platform/ctr/touch_geometry.hpp"
#endif

namespace devilution {

inline bool PollEvent(SDL_Event *event)
{
#ifdef USE_SDL3
	const bool result = SDL_PollEvent(event);
#elif defined(__3DS__) && defined(USE_SDL1)
	static bool needPump = true;
	if (needPump) {
		SDL_PumpEvents();
		needPump = false;
	}
	const bool result = SDL_PeepEvents(event, 1, SDL_GETEVENT, SDL_ALLEVENTS) > 0;
	if (!result) {
		needPump = true;
	} else if (event->type == SDL_MOUSEMOTION) {
		event->motion.x = CtrTouchToCanvasX(event->motion.x);
	} else if (event->type == SDL_MOUSEBUTTONDOWN || event->type == SDL_MOUSEBUTTONUP) {
		event->button.x = CtrTouchToCanvasX(event->button.x);
	}
#else
	const bool result = SDL_PollEvent(event) != 0;
#endif
#ifdef __3DS__
	ctr_process_resume();
	if (!result && ctr_take_close_request()) {
		event->type = SDL_QUIT;
		return true;
	}
#endif
	if (result) {
		UnlockControllerState(*event);
		ProcessControllerMotion(*event);
	}

	return result;
}

} // namespace devilution
