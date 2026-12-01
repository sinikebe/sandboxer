#include "../../implementations/liquidfun/world.hpp"
#include "../../implementations/multiphase/bridge.hpp"
using Engine = multi::Bridge<liquid::World>;
static void stats(void *ptr, char *text, int size) {
    auto &world = *static_cast<liquid::World *>(ptr);
    const auto b = world.budget();
    std::snprintf(text, size, "EAU %.2f SABLE %.2f E %.6g CHALEUR DE CONTACT %.5g",
                  double(b.water) / multi::quantum, double(b.sand) / multi::quantum, b.energy,
                  world.dampingHeat());
}
static const SbxPrereglage presets[] = {{"liquidfun", "LIQUIDFUN", nullptr}};
extern "C" const SbxMoteur sbx_moteur_lf = {
    "liquidfun",
    "LIQUIDFUN",
    SBX_ETAT_LOCAL | SBX_MILIEU_POREUX,
    SBX_TOUS_MATERIAUX,
    SBX_BIT(SBX_EAU) | SBX_BIT(SBX_SABLE),
    0,
    nullptr,
    1,
    presets,
    "LiquidFun 1.1.0, eau et poudre, masses de contact distinctes, 72x42 max",
    Engine::create,
    Engine::destroy,
    Engine::step,
    Engine::add,
    Engine::draw,
    Engine::inspect,
    stats,
    nullptr,
    Engine::water};
