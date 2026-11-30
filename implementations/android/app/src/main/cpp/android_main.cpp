// SDLActivity loads this entry point from libmain.so.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#ifdef SANDBOXER_COLLECTION
#include <cstring>

int SandboxerMain_cpp_sdl2(int argc, char** argv);
int SandboxerMain_vases_communicants(int argc, char** argv);
int SandboxerMain_margolus_etat(int argc, char** argv);
#else
int SandboxerMain(int argc, char** argv);
#endif

extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv) {
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "1");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
#ifdef SANDBOXER_COLLECTION
    if (argc < 2 || !argv || !argv[1]) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Missing simulation argument");
        return 2;
    }
    // The selected name becomes argv[0]. Desktop options follow it unchanged.
    const char* id = argv[1];
    if (std::strcmp(id, "cpp-sdl2") == 0) {
        return SandboxerMain_cpp_sdl2(argc - 1, argv + 1);
    }
    if (std::strcmp(id, "vases-communicants") == 0) {
        return SandboxerMain_vases_communicants(argc - 1, argv + 1);
    }
    if (std::strcmp(id, "margolus-etat") == 0) {
        return SandboxerMain_margolus_etat(argc - 1, argv + 1);
    }
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unknown simulation: %s", id);
    return 2;
#else
    return SandboxerMain(argc, argv);
#endif
}
