#pragma once

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "../cpp-sdl2/playback.hpp"
#include "../cpp-sdl2/world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace sandboxer::demo {

template<typename World>
struct Scene {
    const char* button;
    void (*populate)(World&);
};

template<typename World>
struct ModeControl {
    const char* onLabel = nullptr;
    const char* offLabel = nullptr;
    bool (*get)(const World&) = nullptr;
    void (*set)(World&, bool) = nullptr;
};

template<typename World>
struct App {
    const char* title;
    int width;
    int height;
    std::vector<Scene<World>> scenes;
    ModeControl<World> mode{};
    std::string (*statistic)(const World&) = nullptr;
};

namespace detail {
constexpr double tick = 1.0 / sandboxer::Playback::baseStepsPerSecond;

inline std::runtime_error sdlError(const char* operation) {
    return std::runtime_error(std::string(operation) + " : " + SDL_GetError());
}

inline std::uint32_t rgb(int r, int g, int b) {
    return 0xff000000u | (std::uint32_t(r) << 16) | (std::uint32_t(g) << 8) | std::uint32_t(b);
}

inline void ink(SDL_Renderer* renderer, std::uint32_t color) {
    SDL_SetRenderDrawColor(renderer, (color >> 16) & 255, (color >> 8) & 255, color & 255, 255);
}

// A compact bitmap alphabet keeps the controls legible without an external font.
constexpr std::uint8_t letters[][5] = {
    {126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
    {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
    {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
    {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
    {62,65,81,33,94},{127,9,25,41,70},{38,73,73,73,50},{1,1,127,1,1},
    {63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},
    {3,4,120,4,3},{97,81,73,69,67}
};
constexpr std::uint8_t digits[][5] = {
    {62,81,73,69,62},{0,66,127,64,0},{98,81,73,73,70},{34,65,73,73,54},
    {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
    {54,73,73,73,54},{6,73,73,41,30}
};
constexpr std::uint8_t plusGlyph[] = {8, 8, 62, 8, 8};
constexpr std::uint8_t minusGlyph[] = {8, 8, 8, 8, 8};
constexpr std::uint8_t dotGlyph[] = {0, 0, 96, 0, 0};
constexpr std::uint8_t percentGlyph[] = {99, 19, 8, 100, 99};

inline void label(SDL_Renderer* renderer, int x, int y, const std::string& caption,
           std::uint32_t color, int scale = 1) {
    std::vector<SDL_Rect> dots;
    for (char c : caption) {
        const std::uint8_t* bits = nullptr;
        if (c >= 'A' && c <= 'Z') bits = letters[c - 'A'];
        if (c >= '0' && c <= '9') bits = digits[c - '0'];
        if (c == '+') bits = plusGlyph;
        if (c == '-') bits = minusGlyph;
        if (c == '.') bits = dotGlyph;
        if (c == '%') bits = percentGlyph;
        if (bits) {
            for (int col = 0; col < 5; ++col) {
                for (int row = 0; row < 7; ++row) {
                    if (bits[col] & (1 << row))
                        dots.push_back({x + col * scale, y + row * scale, scale, scale});
                }
            }
        }
        x += 6 * scale;
    }
    ink(renderer, color);
    if (!dots.empty()) SDL_RenderFillRects(renderer, dots.data(), static_cast<int>(dots.size()));
}

struct Layout {
    SDL_Rect view{}, sand{}, water{}, speedDown{}, speedUp{};
    std::vector<SDL_Rect> scenes;
    SDL_Rect mode{};
    int width, height, speedScale;

    template<typename World>
    Layout(int w, int h, const App<World>& app) : width(w), height(h) {
        const int worldWidth = app.width;
        const int worldHeight = app.height;
        const bool stacked = w < 600;
        speedScale = w >= 780 || stacked ? 2 : 1;
        int top = stacked ? 78 : 46;
        if (app.scenes.size() > 1 || app.mode.get) {
            const int scale = w >= 780 ? 2 : 1;
            int left = 14;
            for (const auto& scene : app.scenes) {
                const int buttonWidth = 20 + 6 * scale * static_cast<int>(std::strlen(scene.button));
                scenes.push_back({left, top, buttonWidth, 28});
                left += buttonWidth + 5;
            }
            if (app.mode.get) {
                const auto longest = std::max(std::strlen(app.mode.onLabel), std::strlen(app.mode.offLabel));
                const int modeWidth = 20 + 6 * scale * static_cast<int>(longest);
                mode = {w - 12 - modeWidth, top, modeWidth, 28};
            }
            top += 36;
        }
        const int availableHeight = h - top - 30;
        const double scale = std::max(0.001, std::min((w - 24.0) / worldWidth, double(availableHeight) / worldHeight));
        const int vw = std::max(1, int(worldWidth * scale)), vh = std::max(1, int(worldHeight * scale));
        view = {(w - vw) / 2, top + (availableHeight - vh) / 2, vw, vh};
        const int sandWidth = w >= 780 ? 116 : 96;
        const int waterWidth = w >= 780 ? 98 : 86;
        water = {w - 12 - waterWidth, 8, waterWidth, 29};
        sand = {water.x - 4 - sandWidth, 8, sandWidth, 29};
        const int buttonWidth = 28;
        const int valueWidth = 4 * 6 * speedScale + 12;
        const int left = stacked ? 14 + 7 * 6 * speedScale + 8
                                 : sand.x - 16 - 2 * buttonWidth - valueWidth;
        speedDown = {left, stacked ? 40 : 8, buttonWidth, 29};
        speedUp = {left + buttonWidth + valueWidth, speedDown.y, buttonWidth, 29};
    }
};

inline bool contains(SDL_Rect r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

struct Camera {
    int zoom = 1;
    int worldWidth, worldHeight;
    SDL_Rect area;
    Camera(int w, int h) : worldWidth(w), worldHeight(h), area{0, 0, w, h} {}

    SDL_Point pixel(SDL_Rect viewport, int x, int y) const {
        return {area.x + (x - viewport.x) * area.w / viewport.w,
                area.y + (y - viewport.y) * area.h / viewport.h};
    }

    void magnify(int next, SDL_Rect viewport, int x, int y) {
        const SDL_Point anchor = pixel(viewport, x, y);
        zoom = std::clamp(next, 1, 8);
        area.w = worldWidth / zoom;
        area.h = worldHeight / zoom;
        area.x = std::clamp(anchor.x - (x - viewport.x) * area.w / viewport.w, 0, worldWidth - area.w);
        area.y = std::clamp(anchor.y - (y - viewport.y) * area.h / viewport.h, 0, worldHeight - area.h);
    }
};

struct Palette {
    struct Row {
        std::uint32_t air;
        std::uint32_t water;
        std::array<std::uint32_t, 8> sand;
    };
    std::vector<Row> rows;

    explicit Palette(int worldHeight) : rows(worldHeight) {
        for (int y = 0; y < worldHeight; ++y) {
            const double depth = double(y) / worldHeight;
            auto& row = rows[y];
            row.air = rgb(182 + int(46 * depth), 205 + int(29 * depth), 203 + int(19 * depth));
            row.water = rgb(64 - int(32 * depth), 164 - int(45 * depth), 172 - int(42 * depth));
            const int band = int(4 * std::sin(y * 0.023) + 2 * std::sin(y * 0.07));
            for (int grain = 0; grain < 8; ++grain) {
                const int tone = (grain - 3) * 4 + band;
                row.sand[grain] = rgb(201 + tone, 154 + tone, 92 + tone);
            }
        }
    }
};

template<typename World>
void drawWorld(SDL_Texture* texture, const World& world, const Palette& palette) {
    const int worldWidth = world.width();
    const int worldHeight = world.height();
    void* pixels = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(texture, nullptr, &pixels, &pitch) < 0) throw sdlError("Texture");
    const auto& cells = world.cells();
    for (int y = 0; y < worldHeight; ++y) {
        auto* out = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(pixels) + y * pitch);
        const auto* cell = cells.data() + y * worldWidth;
        const auto& tones = palette.rows[y];
        const std::uint32_t rowSeed = std::uint32_t(y + 1) * 2654435761u;
        for (int x = 0; x < worldWidth; ++x) {
            switch (cell[x]) {
            case Material::Air: out[x] = tones.air; break;
            case Material::Water:
                out[x] = y > 0 && cell[x - worldWidth] == Material::Air ? 0xffa9e1d7 : tones.water;
                break;
            case Material::Rock:
                out[x] = (y == 0 || cell[x - worldWidth] != Material::Rock) ? 0xff84918b : 0xff4f5c58;
                break;
            case Material::Sand: {
                std::uint32_t noise = rowSeed ^ (std::uint32_t(x) * 2246822519u);
                noise = (noise ^ (noise >> 16)) * 3266489917u;
                out[x] = tones.sand[noise >> 29];
                break;
            }
            }
        }
    }
    SDL_UnlockTexture(texture);
}

template<typename World>
bool deposit(World& world, SDL_Point center, Material material, int brushRadius) {
    bool changed = false;
    for (int dy = -brushRadius; dy <= brushRadius; ++dy) {
        for (int dx = -brushRadius; dx <= brushRadius; ++dx) {
            const int x = center.x + dx, y = center.y + dy;
            if (x < 0 || y < 0 || x >= world.width() || y >= world.height() || dx*dx + dy*dy > brushRadius*brushRadius)
                continue;
            if (world.at(x, y) == Material::Air) {
                const auto temperature = static_cast<std::int16_t>(material == Material::Sand ? 220 : 180);
                world.set(x, y, material, {temperature, 0});
                changed = true;
            }
        }
    }
    return changed;
}

inline void materialButton(SDL_Renderer* renderer, SDL_Rect rect, std::uint32_t color, const char* name,
                    bool selected, int scale) {
    ink(renderer, selected ? 0x344644 : 0x24312f);
    SDL_RenderFillRect(renderer, &rect);
    if (selected) {
        ink(renderer, color);
        SDL_RenderDrawRect(renderer, &rect);
    }
    SDL_Rect swatch{rect.x + 9, rect.y + 10, 8, 8};
    ink(renderer, color);
    SDL_RenderFillRect(renderer, &swatch);
    label(renderer, rect.x + 24, rect.y + (rect.h - 7 * scale) / 2, name, 0xe6eded, scale);
}

inline void speedButton(SDL_Renderer* renderer, SDL_Rect rect, const char* symbol, bool available) {
    ink(renderer, 0x24312f);
    SDL_RenderFillRect(renderer, &rect);
    ink(renderer, available ? 0x697c78 : 0x344644);
    SDL_RenderDrawRect(renderer, &rect);
    label(renderer, rect.x + (rect.w - 10) / 2, rect.y + (rect.h - 14) / 2,
          symbol, available ? 0xf2e9ce : 0x697c78, 2);
}

inline void sceneButton(SDL_Renderer* renderer, SDL_Rect rect, const char* title, bool selected, int scale) {
    ink(renderer, selected ? 0x344644 : 0x24312f);
    SDL_RenderFillRect(renderer, &rect);
    if (selected) {
        ink(renderer, 0x8ea89d);
        SDL_RenderDrawRect(renderer, &rect);
    }
    label(renderer, rect.x + 10, rect.y + (rect.h - 7 * scale) / 2, title, 0xe6eded, scale);
}

template<typename World>
void drawControls(SDL_Renderer* renderer, const Layout& layout, bool paused, Material brush, int zoom,
                  const sandboxer::Playback& playback, const App<World>& app, int scene, const World& world) {
    const int scale = layout.width >= 780 ? 2 : 1;
    label(renderer, 14, 15, "SANDBOXER", 0xf2e9ce, 2);
    label(renderer, 143, 22 - (7 * scale) / 2, paused ? "PAUSE" : "SIMULATION",
          paused ? 0xe5bc80 : 0x91cabe, scale);
    materialButton(renderer, layout.sand, 0xe3b77a, "1 SABLE", brush == Material::Sand, scale);
    materialButton(renderer, layout.water, 0x71c6cc, "2 EAU", brush == Material::Water, scale);
    const auto down = layout.speedDown;
    const auto up = layout.speedUp;
    const int speedY = down.y + (down.h - 7 * layout.speedScale) / 2;
    label(renderer, down.x - (7 * 6 * layout.speedScale + 8), speedY, "VITESSE", 0xbac9c5, layout.speedScale);
    speedButton(renderer, down, "-", playback.canSlowDown());
    speedButton(renderer, up, "+", playback.canSpeedUp());
    const char* speedLabel = playback.label();
    const int textWidth = static_cast<int>(std::strlen(speedLabel)) * 6 * layout.speedScale;
    label(renderer, (down.x + down.w + up.x - textWidth) / 2, speedY, speedLabel, 0xe5bc80, layout.speedScale);
    for (int i = 0; i < static_cast<int>(layout.scenes.size()); ++i) {
        sceneButton(renderer, layout.scenes[i], app.scenes[i].button, i == scene, scale);
    }
    if (app.mode.get) {
        const char* mode = app.mode.get(world) ? app.mode.onLabel : app.mode.offLabel;
        sceneButton(renderer, layout.mode, mode, false, scale);
    }
    if (app.statistic && !layout.scenes.empty()) {
        const auto& last = layout.scenes.back();
        const int left = last.x + last.w + 12;
        const int room = layout.mode.x - 12 - left;
        const auto text = app.statistic(world);
        const int units = static_cast<int>(text.size()) * 6;
        const int fontSize = units * scale <= room ? scale : 1;
        if (units <= room) {
            label(renderer, left, last.y + (last.h - 7 * fontSize) / 2, text, 0xa6b9b3, fontSize);
        }
    }
    const int hintScale = layout.width >= 960 ? 2 : 1;
    const char* hint = "CLIC DEPOSER   ESPACE PAUSE   N PAS   R RESET   MOLETTE ZOOM   0 VUE";
    const int y = layout.height - 15 - (7 * hintScale) / 2;
    label(renderer, 14, y, hint, 0xbac9c5, hintScale);
    label(renderer, layout.width - 14 - 7 * 6 * hintScale, y, "ZOOM X" + std::to_string(zoom), 0xe5bc80, hintScale);
}

template<typename World>
int run(const App<World>& app, bool smoke) {
    const int worldWidth = app.width;
    const int worldHeight = app.height;
    const int brushRadius = std::max(1, worldWidth / 384);
    using Window = std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)>;
    using Renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>;
    using Texture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;
    Window window(SDL_CreateWindow(app.title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   1152, 710, SDL_WINDOW_RESIZABLE), SDL_DestroyWindow);
    if (!window) throw sdlError("Fenêtre");
    SDL_SetWindowMinimumSize(window.get(), 490, 340);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    Renderer renderer(SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC),
                      SDL_DestroyRenderer);
    if (!renderer) renderer.reset(SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE));
    if (!renderer) throw sdlError("Rendu");
    Texture texture(SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                      worldWidth, worldHeight), SDL_DestroyTexture);
    if (!texture) throw sdlError("Texture");

    World world(worldWidth, worldHeight);
    int scene = 0;
    app.scenes.front().populate(world);
    const Palette palette(worldHeight);
    Camera camera(worldWidth, worldHeight);
    Material brush = Material::Sand;
    bool running = true, paused = false, painting = false, dirty = true;
    const double frequency = double(SDL_GetPerformanceFrequency());
    auto previous = SDL_GetPerformanceCounter();
    Uint64 nextInspection = 0;
    sandboxer::Playback playback;
    int frames = 0;
    while (running) {
        int w, h;
        SDL_GetWindowSize(window.get(), &w, &h);
        const Layout layout(w, h, app);
        const auto start = SDL_GetPerformanceCounter();
        int steps = paused ? 0 : playback.stepsDue(smoke ? tick : (start - previous) / frequency);
        previous = start;

        auto loadScene = [&](int index) {
            const bool mode = app.mode.get && app.mode.get(world);
            scene = index;
            app.scenes[scene].populate(world);
            if (app.mode.set) app.mode.set(world, mode);
            camera = Camera(worldWidth, worldHeight);
            playback.clearFraction();
            steps = 0;
            dirty = true;
            painting = false;
        };
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) running = false;
            if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) painting = false;
            if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                switch (event.key.keysym.sym) {
                case SDLK_ESCAPE: running = false; break;
                case SDLK_SPACE: paused = !paused; playback.clearFraction(); steps = 0; break;
                case SDLK_n: paused = true; playback.clearFraction(); steps = 0; world.step(); dirty = true; break;
                case SDLK_MINUS: case SDLK_KP_MINUS: playback.adjustSpeed(-1); break;
                case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: playback.adjustSpeed(1); break;
                case SDLK_r: loadScene(scene); break;
                case SDLK_F1: case SDLK_F2: case SDLK_F3: {
                    const int next = event.key.keysym.sym - SDLK_F1;
                    if (app.scenes.size() > 1 && next < static_cast<int>(app.scenes.size())) loadScene(next);
                    break;
                }
                case SDLK_m: if (app.mode.get) app.mode.set(world, !app.mode.get(world)); break;
                case SDLK_0: case SDLK_KP_0: camera = Camera(worldWidth, worldHeight); break;
                case SDLK_1: case SDLK_KP_1: brush = Material::Sand; break;
                case SDLK_2: case SDLK_KP_2: brush = Material::Water; break;
                }
            }
            if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
                const int x = event.button.x, y = event.button.y;
                if (contains(layout.speedDown, x, y)) playback.adjustSpeed(-1);
                else if (contains(layout.speedUp, x, y)) playback.adjustSpeed(1);
                else if (contains(layout.sand, x, y)) brush = Material::Sand;
                else if (contains(layout.water, x, y)) brush = Material::Water;
                else if (app.mode.get && contains(layout.mode, x, y)) app.mode.set(world, !app.mode.get(world));
                else if (contains(layout.view, x, y)) {
                    painting = true;
                    if (deposit(world, camera.pixel(layout.view, x, y), brush, brushRadius)) dirty = true;
                } else {
                    for (int i = 0; i < static_cast<int>(layout.scenes.size()); ++i) {
                        if (contains(layout.scenes[i], x, y)) loadScene(i);
                    }
                }
            }
            if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT) painting = false;
            if (event.type == SDL_MOUSEWHEEL) {
                int x, y;
                SDL_GetMouseState(&x, &y);
                int delta = event.wheel.y;
                if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) delta = -delta;
                if (delta && contains(layout.view, x, y)) {
                    camera.magnify(delta > 0 ? camera.zoom * 2 : camera.zoom / 2, layout.view, x, y);
                }
            }
        }
        int mouseX, mouseY;
        const auto buttons = SDL_GetMouseState(&mouseX, &mouseY);
        if (painting && (buttons & SDL_BUTTON_LMASK) && contains(layout.view, mouseX, mouseY)) {
            if (deposit(world, camera.pixel(layout.view, mouseX, mouseY), brush, brushRadius)) dirty = true;
        }
        for (int i = 0; i < steps; ++i) {
            world.step();
            dirty = true;
            // Keep controls responsive when a busy scene cannot sustain the selected speed.
            if ((SDL_GetPerformanceCounter() - start) / frequency >= tick) break;
        }
        if (app.statistic && start >= nextInspection) {
            nextInspection = start + SDL_GetPerformanceFrequency() / 4;
            std::string title = app.title;
            if (SDL_GetMouseFocus() == window.get() && contains(layout.view, mouseX, mouseY)) {
                const auto pixel = camera.pixel(layout.view, mouseX, mouseY);
                const auto state = world.state(pixel.x, pixel.y);
                const char* names[] = {"Air", "Eau", "Sable", "Roche"};
                const auto material = static_cast<unsigned>(world.at(pixel.x, pixel.y));
                char info[128];
                std::snprintf(info, sizeof(info), " | %s (%d, %d) | Température %d | Humidité %u",
                              names[material], pixel.x, pixel.y, int(state.temperature), unsigned(state.humidity));
                title += info;
            }
            if (title != SDL_GetWindowTitle(window.get())) SDL_SetWindowTitle(window.get(), title.c_str());
        }
        if (dirty) {
            drawWorld(texture.get(), world, palette);
            dirty = false;
        }

        ink(renderer.get(), 0x172322);
        SDL_RenderClear(renderer.get());
        if (SDL_RenderCopy(renderer.get(), texture.get(), &camera.area, &layout.view) < 0) throw sdlError("Affichage");
        drawControls(renderer.get(), layout, paused, brush, camera.zoom, playback, app, scene, world);
        if (contains(layout.view, mouseX, mouseY)) {
            const int radius = std::max(3, brushRadius * layout.view.w / camera.area.w);
            SDL_Rect cursor{mouseX - radius, mouseY - radius, radius*2 + 1, radius*2 + 1};
            ink(renderer.get(), 0x384944);
            SDL_RenderDrawRect(renderer.get(), &cursor);
        }
        SDL_RenderPresent(renderer.get());
        if (smoke && ++frames == 4) {
            std::printf("OK : SDL2, %d x %d, 4 pas simules et affiches\n", worldWidth, worldHeight);
            break;
        }
        const double left = tick - (SDL_GetPerformanceCounter() - start) / frequency;
        if (left >= 0.001) SDL_Delay(static_cast<Uint32>(left * 1000));
    }
    return 0;
}
} // namespace detail

template<typename World>
int launch(int argc, char** argv, const App<World>& app) {
    const bool smoke = argc == 2 && std::strcmp(argv[1], "--smoke-test") == 0;
    if (argc > 1 && !smoke) {
        std::fprintf(stderr, "Usage: %s [--smoke-test]\n", argv[0]);
        return 2;
    }
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        std::fprintf(stderr, "SDL2: %s\n", SDL_GetError());
        return 1;
    }
    try {
        const int result = detail::run(app, smoke);
        SDL_Quit();
        return result;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        SDL_Quit();
        return 1;
    }
}

} // namespace sandboxer::demo
