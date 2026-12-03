// The engine owns main: SDL's main callbacks drive the app (no blocking loop, as browsers and mobile lifecycles
// require). Linked into game executables through the quench_main object library (quench_add_game()).

#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "AppState.h"

#include "core/Platform.h"

#if QUENCH_PLATFORM_WEB
#include <emscripten/emscripten.h>
#endif

using quench::app::detail::AppState;

#if QUENCH_PLATFORM_APPLE
extern "C" void quench_app_with_autorelease_pool(void (*run)(void*), void* context); // AutoreleasePoolApple.m
#endif

namespace {

// Runs a frame or an event of the app. On Apple platforms what Objective-C code autoreleased in it is released at
// its end (AutoreleasePoolApple.m): nothing else would release it on macOS.
template <typename Run>
SDL_AppResult callback(Run run) {
#if QUENCH_PLATFORM_APPLE
    struct Call {
        Run* run;
        SDL_AppResult result;
    } call{&run, SDL_APP_CONTINUE};
    quench_app_with_autorelease_pool(
        [](void* context) {
            auto* c = static_cast<Call*>(context);
            c->result = (*c->run)();
        },
        &call);
    return call.result;
#else
    return run();
#endif
}

} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv) {
    auto* state = new AppState();
    *appstate = state;
    return quench::app::detail::init(*state, argc, argv);
}

SDL_AppResult SDL_AppIterate(void* appstate) {
    return callback([appstate] { return quench::app::detail::iterate(*static_cast<AppState*>(appstate)); });
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    return callback(
        [appstate, event] { return quench::app::detail::event(*static_cast<AppState*>(appstate), *event); });
}

void SDL_AppQuit(void* appstate, SDL_AppResult result) {
    auto* state = static_cast<AppState*>(appstate);
    if (!state) return;
    quench::app::detail::quit(*state, result);
    delete state;
#if QUENCH_PLATFORM_WEB
    // A page has no process to end: its shell (cmake/shell.web.html) is told, with the exit code.
    EM_ASM(
        {
            if (Module['quenchEnded']) Module['quenchEnded']($0);
        },
        result == SDL_APP_FAILURE ? 1 : 0);
#endif
}
