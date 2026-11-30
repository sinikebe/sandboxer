#pragma once

namespace sandboxer {

class World;

// Replaces the current contents with the same initial landscape on every call.
void populateDemo(World& world);

}
