// A window showing a FIFO cache and an LRU cache side by side.

#include "core/Simulator.h"

#include <allegro5/allegro.h>
#include <allegro5/allegro_font.h>
#include <allegro5/allegro_primitives.h>
#include <allegro5/allegro_ttf.h>

#include <iostream>

namespace {

using std::to_string;

const int kWidth = 1280, kHeight = 720;
ALLEGRO_FONT* font = nullptr;
ALLEGRO_COLOR white, black;

void text(float x, float y, ALLEGRO_COLOR color, const std::string& s) {
    al_draw_text(font, color, x, y, ALLEGRO_ALIGN_LEFT, s.c_str());
}

// One cache: its counters, then a row per set with a box per line.
void drawCache(const Simulator& sim, std::size_t which, float x, float y, float w, float h) {
    const Cache& cache = sim.cache(which);
    const CacheStats& stats = cache.stats();
    const int tagDigits = hexWidth(sim.config().tagBits());
    const AccessResult* last = sim.position() > 0 ? &sim.history()[sim.position() - 1][which] : nullptr;

    text(x, y, white, cache.policyName() + "   hits " + to_string(stats.hits) + "   misses " +
                          to_string(stats.misses) + "   hit rate " + percent(stats.hitRate()));
    if (last && last->hit) text(x, y + 28, white, "HIT");
    if (last && !last->hit) {
        text(x, y + 28, white, last->evictedTag ? "MISS, evicted tag " + hexDigits(*last->evictedTag, tagDigits) : "MISS");
    }

    const std::size_t sets = cache.numSets(), ways = sim.config().associativity;
    const float left = x + 70, top = y + 70;
    const float cellW = (w - 70) / static_cast<float>(ways);
    const float cellH = std::min((h - 70) / static_cast<float>(sets), 70.0f);
    for (std::size_t s = 0; s < sets; ++s) {
        const float cy = top + static_cast<float>(s) * cellH;
        text(x, cy + 8, white, "set " + to_string(s));
        for (std::size_t way = 0; way < ways; ++way) {
            const CacheLine& line = cache.set(s)[way];
            const float cx = left + static_cast<float>(way) * cellW;
            const bool justUsed = last && last->setIndex == s && last->way == way;
            al_draw_rectangle(cx, cy, cx + cellW - 6, cy + cellH - 6, white, justUsed ? 5 : 1);
            if (line.valid) text(cx + 8, cy + 8, white, hexDigits(line.tag, tagDigits) + (line.dirty ? " *" : ""));
        }
    }
}

void draw(const Simulator& sim, const std::string& traceName, bool playing, int speed) {
    al_clear_to_color(black);
    const std::size_t done = sim.position(), total = sim.trace().size();
    text(20, 16, white, "Trace: " + traceName + "   request " + to_string(done) + " of " + to_string(total));

    if (done == 0) {
        text(20, 46, white, "Press Space to send the first request");
    } else {
        const MemRequest& request = sim.trace()[done - 1];
        const AddressParts parts = sim.config().split(request.address);
        text(20, 46, white, toString(request) + "   ->   tag " + hexDigits(parts.tag, hexWidth(sim.config().tagBits())) + "   set " + to_string(parts.index) +
                                "   offset " + to_string(parts.offset));
    }

    const float cacheW = (kWidth - 60) / 2.0f;
    for (std::size_t i = 0; i < sim.cacheCount(); ++i) {
        drawCache(sim, i, 20 + static_cast<float>(i) * (cacheW + 20), 100, cacheW, kHeight - 200);
    }

    text(20, kHeight - 70, white, "Each box is one cache line and shows its tag. * = written to. Thick outline = the line just used.");
    text(20, kHeight - 40, white, "Space step   P " + std::string(playing ? "pause" : "play") + "   Up/Down speed (" +
                                     to_string(speed) + "/s)   R reset   T next trace   Esc quit");
}

}  // namespace

int main(int argc, char* argv[]) {
    CacheConfig config;
    std::vector<NamedTrace> traces;
    std::size_t current = 0;
    try {
        const Options options = parseOptions(std::vector<std::string>(argv + 1, argv + argc));
        if (options.showHelp) {
            std::cout << "usage: cachesim_gui [options]\n\n" << optionsHelp();
            return 0;
        }
        config = options.config;
        if (options.traceFile) {
            traces.push_back({*options.traceFile, "", TraceReader::load(*options.traceFile, config.addressBits)});
        }
        for (NamedTrace& trace : TraceGenerator(config).builtins()) {
            if (options.builtin && trace.name == *options.builtin) current = traces.size();
            traces.push_back(std::move(trace));
        }
        if (config.numSets() > 8 || config.associativity > 8) {
            throw std::invalid_argument("this cache is too big to draw (at most 8 sets of 8 lines)");
        }
    } catch (const std::exception& error) {
        std::cerr << "cachesim_gui: " << error.what() << "\n(run with --help for usage)\n";
        return 2;
    }

    if (!al_init() || !al_install_keyboard() || !al_init_font_addon() || !al_init_ttf_addon() ||
        !al_init_primitives_addon()) {
        std::cerr << "cachesim_gui: could not initialize Allegro\n";
        return 1;
    }
    ALLEGRO_DISPLAY* display = al_create_display(kWidth, kHeight);
    if (!display) {
        std::cerr << "cachesim_gui: could not open a window\n";
        return 1;
    }
    al_set_window_title(display, "Cache Simulator: FIFO vs LRU");

    // High-DPI screens: scale to the real backbuffer.
    ALLEGRO_TRANSFORM transform;
    al_identity_transform(&transform);
    al_scale_transform(&transform, static_cast<float>(al_get_display_width(display)) / kWidth,
                       static_cast<float>(al_get_display_height(display)) / kHeight);
    al_use_transform(&transform);

    font = al_load_ttf_font(CACHESIM_ASSET_DIR "/JetBrainsMono-Regular.ttf", 16, 0);
    if (!font) font = al_create_builtin_font();
    white = al_map_rgb(255, 255, 255);
    black = al_map_rgb(0, 0, 0);

    int speed = 4;  // steps per second while playing
    ALLEGRO_TIMER* timer = al_create_timer(1.0 / speed);
    ALLEGRO_EVENT_QUEUE* queue = al_create_event_queue();
    al_register_event_source(queue, al_get_display_event_source(display));
    al_register_event_source(queue, al_get_keyboard_event_source());
    al_register_event_source(queue, al_get_timer_event_source(timer));
    al_start_timer(timer);

    auto sim = std::make_unique<Simulator>(config, traces[current].requests);
    bool playing = false;
    while (true) {
        draw(*sim, traces[current].name, playing, speed);
        al_flip_display();

        ALLEGRO_EVENT event;
        al_wait_for_event(queue, &event);
        if (event.type == ALLEGRO_EVENT_DISPLAY_CLOSE) break;
        if (event.type == ALLEGRO_EVENT_TIMER && playing) {
            if (sim->finished()) playing = false;
            else sim->step();
        }
        if (event.type != ALLEGRO_EVENT_KEY_CHAR) continue;

        const int key = event.keyboard.keycode;
        if (key == ALLEGRO_KEY_ESCAPE) break;
        if (key == ALLEGRO_KEY_SPACE) {
            playing = false;
            if (!sim->finished()) sim->step();
        }
        if (key == ALLEGRO_KEY_P) playing = !playing;
        if (key == ALLEGRO_KEY_UP) speed = std::min(speed * 2, 64);
        if (key == ALLEGRO_KEY_DOWN) speed = std::max(speed / 2, 1);
        al_set_timer_speed(timer, 1.0 / speed);
        if (key == ALLEGRO_KEY_R || key == ALLEGRO_KEY_T) {
            if (key == ALLEGRO_KEY_T) current = (current + 1) % traces.size();
            sim = std::make_unique<Simulator>(config, traces[current].requests);
            playing = false;
        }
    }

    al_destroy_font(font);
    al_destroy_event_queue(queue);
    al_destroy_timer(timer);
    al_destroy_display(display);
    return 0;
}
