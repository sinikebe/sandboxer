#include "../demo/app.hpp"
#include "scene.hpp"
#include "world.hpp"

int main(int argc, char** argv) {
    using World = sandboxer::World;
    const sandboxer::demo::App<World> app{
        "Sandboxer", 1920, 1080,
        {{"SABLE", sandboxer::populateDemo}}
    };
    return sandboxer::demo::launch(argc, argv, app);
}
