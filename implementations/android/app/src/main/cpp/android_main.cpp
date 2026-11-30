// SDLActivity loads this entry point from libmain.so. Each flavor compiles
// its existing desktop entry point under the SandboxerMain name.
#define SDL_MAIN_HANDLED
#include <SDL.h>

int SandboxerMain(int argc, char** argv);

extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv) {
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "1");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    return SandboxerMain(argc, argv);
}
