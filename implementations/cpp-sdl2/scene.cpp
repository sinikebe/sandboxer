#include "scene.hpp"
#include "sand-scene.hpp"

namespace sandboxer {

void populateDemo(World& world) {
    world = World(world.width(), world.height());
    fillDune(world);
}

}
