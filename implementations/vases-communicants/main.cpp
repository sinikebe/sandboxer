#include "../demo/app.hpp"
#include "scene.hpp"
#include "world.hpp"

int main(int argc, char** argv) {
    using World = vases::World;
    const sandboxer::demo::App<World> app{
        "Sandboxer - Vases communicants", 320, 180,
        {{"F1 U OUVERT", [](World& w) { vases::populateU(w, false); }},
         {"F2 U FERME", [](World& w) { vases::populateU(w, true); }},
         {"F3 SABLE", vases::populateSandDemo}},
        {"M PRESSION", "M GRAVITE",
         [](const World& w) { return w.pressureEnabled(); },
         [](World& w, bool enabled) { w.setPressureEnabled(enabled); }},
        [](const World& w) { return "TRANSFERTS " + std::to_string(w.transfers()); }
    };
    return sandboxer::demo::launch(argc, argv, app);
}
