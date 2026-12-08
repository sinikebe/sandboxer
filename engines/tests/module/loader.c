/* Loads the module the way a game engine loads an extension, and runs it. */
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    void *module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    int (*run)(void) = (int (*)(void))dlsym(module, "sandboxer_module_run");
    const int water = run ? run() : -1;
    printf("module: %d water pixels\n", water);
    return water == 16 ? 0 : 1;
}
