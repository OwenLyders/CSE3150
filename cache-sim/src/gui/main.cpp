// cachesim_gui: steps through a trace one request at a time and shows a FIFO cache and an
// LRU cache side by side. Cache settings come from the same flags as cachesim_cli, e.g.
//   cachesim_gui --cache 64 --block 4 --ways 4 --builtin hot-cold

#include "App.h"
#include "Renderer.h"

#include <allegro5/allegro.h>
#include <allegro5/allegro_font.h>
#include <allegro5/allegro_primitives.h>
#include <allegro5/allegro_ttf.h>

#include <iostream>
#include <memory>

namespace {

const char* const kFontFile = "JetBrainsMono-Regular.ttf";
const char* const kKeys = "Space step   P play/pause   Up/Down speed   R reset   T next trace   Esc quit";

Command commandForKey(int keycode) {
    switch (keycode) {
        case ALLEGRO_KEY_SPACE: return Command::Step;
        case ALLEGRO_KEY_P: return Command::TogglePlay;
        case ALLEGRO_KEY_UP: return Command::Faster;
        case ALLEGRO_KEY_DOWN: return Command::Slower;
        case ALLEGRO_KEY_R: return Command::Reset;
        case ALLEGRO_KEY_T: return Command::NextTrace;
        case ALLEGRO_KEY_ESCAPE: return Command::Quit;
        default: return Command::None;
    }
}

// Holding a key down repeats stepping and speed changes, nothing else.
bool repeatsWhenHeld(Command command) {
    return command == Command::Step || command == Command::Faster || command == Command::Slower;
}

// The font ships in assets/. Look in the source tree, then the current folder, then next to
// the executable.
std::string findFont() {
    std::vector<std::string> candidates;
#ifdef CACHESIM_ASSET_DIR
    candidates.push_back(std::string(CACHESIM_ASSET_DIR) + "/" + kFontFile);
#endif
    candidates.push_back(std::string("assets/") + kFontFile);
    if (ALLEGRO_PATH* path = al_get_standard_path(ALLEGRO_RESOURCES_PATH)) {
        al_append_path_component(path, "assets");
        al_set_path_filename(path, kFontFile);
        candidates.push_back(al_path_cstr(path, ALLEGRO_NATIVE_PATH_SEP));
        al_destroy_path(path);
    }
    for (const std::string& candidate : candidates) {
        if (al_filename_exists(candidate.c_str())) return candidate;
    }
    return candidates.front();
}

void runWindow(ALLEGRO_DISPLAY* display, App& app, const Renderer& renderer) {
    ALLEGRO_TIMER* timer = al_create_timer(1.0 / 60.0);
    ALLEGRO_EVENT_QUEUE* queue = al_create_event_queue();
    al_register_event_source(queue, al_get_display_event_source(display));
    al_register_event_source(queue, al_get_keyboard_event_source());
    al_register_event_source(queue, al_get_timer_event_source(timer));
    al_start_timer(timer);

    bool running = true;
    bool redraw = true;
    double lastTime = al_get_time();
    while (running) {
        ALLEGRO_EVENT event;
        al_wait_for_event(queue, &event);

        if (event.type == ALLEGRO_EVENT_TIMER) {
            const double now = al_get_time();
            app.update(now - lastTime);
            lastTime = now;
            redraw = true;
        } else if (event.type == ALLEGRO_EVENT_KEY_CHAR) {
            const Command command = commandForKey(event.keyboard.keycode);
            if (!event.keyboard.repeat || repeatsWhenHeld(command)) {
                running = app.handle(command);
                redraw = true;
            }
        } else if (event.type == ALLEGRO_EVENT_DISPLAY_CLOSE) {
            running = false;
        }

        if (running && redraw && al_is_event_queue_empty(queue)) {
            renderer.draw(app);
            al_flip_display();
            redraw = false;
        }
    }

    al_destroy_event_queue(queue);
    al_destroy_timer(timer);
}

}  // namespace

int main(int argc, char* argv[]) {
    // Parse everything and load the trace before opening a window, so a typo just prints an error.
    std::unique_ptr<App> app;
    try {
        const Options options = parseOptions(std::vector<std::string>(argv + 1, argv + argc));
        if (options.showHelp) {
            std::cout << "usage: cachesim_gui [options]\n\n"
                         "Steps through a trace one request at a time and shows a FIFO cache and an LRU cache\n"
                         "side by side. Starts on the first built-in trace unless you choose one.\n\n"
                      << optionsHelp() << "\nKeys:\n  " << kKeys << "\n";
            return 0;
        }
        if (options.config.associativity > Renderer::kMaxWays) {
            throw std::invalid_argument("the cache grids fit at most " + std::to_string(Renderer::kMaxWays) +
                                        " ways; cachesim_cli handles any setting");
        }
        app = std::make_unique<App>(options);
    } catch (const std::exception& error) {
        std::cerr << "cachesim_gui: " << error.what() << "\n(run with --help for usage)\n";
        return 2;
    }

    if (!al_init() || !al_install_keyboard() || !al_init_font_addon() || !al_init_ttf_addon() ||
        !al_init_primitives_addon()) {
        std::cerr << "cachesim_gui: could not initialize Allegro\n";
        return 1;
    }
    al_set_new_display_option(ALLEGRO_SAMPLE_BUFFERS, 1, ALLEGRO_SUGGEST);  // smoother edges
    al_set_new_display_option(ALLEGRO_SAMPLES, 4, ALLEGRO_SUGGEST);
    ALLEGRO_DISPLAY* display = al_create_display(Renderer::kWidth, Renderer::kHeight);
    if (!display) {
        std::cerr << "cachesim_gui: could not open a " << Renderer::kWidth << "x" << Renderer::kHeight << " window\n";
        return 1;
    }
    al_set_window_title(display, "Cache Simulator: FIFO vs LRU");

    // On high-DPI screens the backbuffer can be bigger than the 1280x720 we asked for.
    ALLEGRO_TRANSFORM transform;
    al_identity_transform(&transform);
    al_scale_transform(&transform, static_cast<float>(al_get_display_width(display)) / Renderer::kWidth,
                       static_cast<float>(al_get_display_height(display)) / Renderer::kHeight);
    al_use_transform(&transform);

    {
        const Renderer renderer(findFont());
        if (renderer.usingFallbackFont()) {
            std::cerr << "cachesim_gui: could not load assets/" << kFontFile << "; using Allegro's built-in font\n";
        }
        runWindow(display, *app, renderer);
    }  // the renderer frees its fonts here, while the display still exists

    al_destroy_display(display);
    return 0;
}
