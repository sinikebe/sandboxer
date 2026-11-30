#include "../demo/app.hpp"
#include "scene.hpp"
#include "world.hpp"

int main(int argc, char** argv) {
    using World = margolus::World;
    const sandboxer::demo::App<World> app{
        "Sandboxer - Margolus", 1920, 1080,
        {{"F1 SABLE", margolus::populateSandDemo}, {"F2 NUAGE", margolus::populateCloud}},
        {"M TUILES ACTIVES", "M GRILLE ENTIERE",
         [](const World& w) { return w.tiled(); },
         [](World& w, bool enabled) { w.setTiled(enabled); }},
        [](const World& w) {
            char text[32];
            std::snprintf(text, sizeof(text), "TUILES VISITEES %.1f%%", 100 * w.activeTileFraction());
            return std::string(text);
        }
    };
    return sandboxer::demo::launch(argc, argv, app);
}
