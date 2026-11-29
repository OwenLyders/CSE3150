// cachesim_gui: steps through a trace one request at a time and shows a FIFO cache and an
// LRU cache side by side. Cache settings come from the same flags as cachesim_cli, e.g.
//   cachesim_gui --cache 64 --block 4 --ways 4 --builtin hot-cold

#include "core/Simulator.h"

#include <allegro5/allegro.h>
#include <allegro5/allegro_font.h>
#include <allegro5/allegro_primitives.h>
#include <allegro5/allegro_ttf.h>

#include <iostream>

namespace {

// ---- App: playback state ----

// What the user can ask for. commandForKey() maps keys to these.
enum class Command { None, Step, TogglePlay, Faster, Slower, Reset, NextTrace, Quit };

// The GUI's state, without any drawing or Allegro: the traces it can show, a simulator for
// the current one, and playback. Renderer only reads it.
class App {
public:
    // Loads the --trace file (if any) and the five built-in traces. Throws if the file is bad.
    explicit App(const Options& options) : config_(options.config) {
        if (options.traceFile) {
            traces_.push_back({*options.traceFile, "", TraceReader::load(*options.traceFile, config_.addressBits)});
        }
        std::size_t first = 0;
        for (NamedTrace& trace : TraceGenerator(config_).builtins()) {
            if (options.builtin && trace.name == *options.builtin) first = traces_.size();
            traces_.push_back(std::move(trace));
        }
        load(first);
    }

    // Returns false when the user wants to quit.
    bool handle(Command command) {
        switch (command) {
            case Command::Step:
                playing_ = false;
                if (!sim_->finished()) sim_->step();
                break;
            case Command::TogglePlay:
                playing_ = !playing_;
                if (playing_ && sim_->finished()) sim_->reset();  // at the end, play starts over
                untilNextStep_ = 0.0;
                break;
            case Command::Faster:
                speed_ = std::min(speed_ * 2, 128.0);
                untilNextStep_ = std::min(untilNextStep_, 1.0 / speed_);  // takes effect now
                break;
            case Command::Slower:
                speed_ = std::max(speed_ / 2, 0.5);
                break;
            case Command::Reset:
                playing_ = false;
                sim_->reset();
                break;
            case Command::NextTrace:
                load((traceIndex_ + 1) % traces_.size());
                break;
            case Command::Quit:
                return false;
            case Command::None:
                break;
        }
        return true;
    }

    // Moves playback forward by `seconds` of wall-clock time.
    void update(double seconds) {
        if (!playing_) return;
        untilNextStep_ -= std::min(seconds, 0.25);  // after a stall, don't race ahead
        while (untilNextStep_ <= 0.0 && !sim_->finished()) {
            sim_->step();
            untilNextStep_ += 1.0 / speed_;
        }
        if (sim_->finished()) playing_ = false;
    }

    const Simulator& simulator() const { return *sim_; }
    const NamedTrace& trace() const { return traces_[traceIndex_]; }
    std::size_t traceIndex() const { return traceIndex_; }
    std::size_t traceCount() const { return traces_.size(); }
    bool playing() const { return playing_; }
    double stepsPerSecond() const { return speed_; }

private:
    void load(std::size_t traceIndex) {
        traceIndex_ = traceIndex;
        sim_ = std::make_unique<Simulator>(config_, traces_[traceIndex_].requests);
        playing_ = false;
    }

    CacheConfig config_;
    std::vector<NamedTrace> traces_;
    std::size_t traceIndex_ = 0;
    std::unique_ptr<Simulator> sim_;
    bool playing_ = false;
    double speed_ = 2.0;  // requests per second, 0.5 to 128
    double untilNextStep_ = 0.0;
};

// ---- Renderer: drawing ----

struct Box {
    float x, y, w, h;
};

// Draws the whole window from the App's state; it never changes the simulation.
// Top: the current request. Left: the trace. Middle: one grid per policy. Bottom: statistics.
class Renderer {
public:
    static constexpr int kWidth = 1280;
    static constexpr int kHeight = 720;

    // Whether the cache is small enough to draw: at most 8 rows of 4 lines per grid.
    static bool fits(const CacheConfig& config);

    // Loads the TTF font at fontPath, or falls back to Allegro's small built-in font.
    explicit Renderer(const std::string& fontPath);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void draw(const App& app) const;

private:
    void drawRequestBar(const App& app, Box box) const;
    void drawTrace(const App& app, Box box) const;
    void drawCache(const App& app, std::size_t cacheIndex, Box box) const;
    void drawLine(const CacheLine& line, const CacheConfig& config, Box cell, const AccessResult* touched,
                  bool nextVictim) const;
    void drawStats(const App& app, Box box) const;

    ALLEGRO_FONT* small_;
    ALLEGRO_FONT* body_;
    ALLEGRO_FONT* large_;
};

using std::to_string;

constexpr std::size_t kColumns = 4;  // lines drawn per row of a grid; more ways wrap
constexpr std::size_t kMaxRows = 8;

ALLEGRO_COLOR rgb(unsigned hex) {
    return al_map_rgb(static_cast<unsigned char>(hex >> 16), static_cast<unsigned char>(hex >> 8),
                      static_cast<unsigned char>(hex));
}

// Each address field has one color, used for its bits in the top bar and for the matching
// part of the grid: tags, the current set, the byte at the offset.
struct Palette {
    ALLEGRO_COLOR background = rgb(0x0F1117), panel = rgb(0x171A21), border = rgb(0x2A2F3A);
    ALLEGRO_COLOR text = rgb(0xE6E9EF), dim = rgb(0x8B93A5), faint = rgb(0x4B5263);
    ALLEGRO_COLOR emptyLine = rgb(0x1B1F27), validLine = rgb(0x242A38), highlight = rgb(0x282C42);
    ALLEGRO_COLOR hit = rgb(0x3FB950), miss = rgb(0xF85149), evict = rgb(0xE3B341), dirty = rgb(0xFF7EB6);
    ALLEGRO_COLOR tag = rgb(0x58A6FF), index = rgb(0xC297FF), offset = rgb(0x39D3C3);
};
const Palette c;

float toFloat(std::size_t n) {
    return static_cast<float>(n);
}

float width(const ALLEGRO_FONT* font, const std::string& text) {
    return static_cast<float>(al_get_text_width(font, text.c_str()));
}

float height(const ALLEGRO_FONT* font) {
    return static_cast<float>(al_get_font_line_height(font));
}

// Draws the text and returns the x where it ends.
float put(const ALLEGRO_FONT* font, ALLEGRO_COLOR color, float x, float y, const std::string& text,
          int align = ALLEGRO_ALIGN_LEFT) {
    al_draw_text(font, color, x, y, align, text.c_str());
    return x + width(font, text);
}

void drawPanel(Box box) {
    al_draw_filled_rounded_rectangle(box.x, box.y, box.x + box.w, box.y + box.h, 6, 6, c.panel);
    al_draw_rounded_rectangle(box.x, box.y, box.x + box.w, box.y + box.h, 6, 6, c.border, 1);
}

// The request the window describes: the one just processed, or the first one before any step.
std::size_t focus(const Simulator& sim) {
    return sim.position() > 0 ? sim.position() - 1 : 0;
}

bool Renderer::fits(const CacheConfig& config) {
    return config.numSets() * ((config.associativity + kColumns - 1) / kColumns) <= kMaxRows;
}

Renderer::Renderer(const std::string& fontPath) {
    auto load = [&](int size) {
        ALLEGRO_FONT* font = al_load_ttf_font(fontPath.c_str(), size, 0);
        return font ? font : al_create_builtin_font();
    };
    small_ = load(12);
    body_ = load(14);
    large_ = load(22);
}

Renderer::~Renderer() {
    for (ALLEGRO_FONT* font : {small_, body_, large_}) al_destroy_font(font);
}

void Renderer::draw(const App& app) const {
    al_clear_to_color(c.background);
    const float margin = 16, gap = 12, barHeight = 96, statsHeight = 84, traceWidth = 268;
    const float middleY = margin + barHeight + gap;
    const float middleHeight = kHeight - margin - statsHeight - gap - middleY;

    drawRequestBar(app, {margin, margin, kWidth - 2 * margin, barHeight});
    drawTrace(app, {margin, middleY, traceWidth, middleHeight});
    const std::size_t caches = app.simulator().cacheCount();
    const float gridsX = margin + traceWidth + gap;
    const float gridWidth = (kWidth - margin - gridsX - gap * toFloat(caches - 1)) / toFloat(caches);
    for (std::size_t i = 0; i < caches; ++i) {
        drawCache(app, i, {gridsX + toFloat(i) * (gridWidth + gap), middleY, gridWidth, middleHeight});
    }
    drawStats(app, {margin, kHeight - margin - statsHeight, kWidth - 2 * margin, statsHeight});
}

// Top bar: the request, its address split into tag, index and offset, and what each policy did.
void Renderer::drawRequestBar(const App& app, Box box) const {
    const Simulator& sim = app.simulator();
    const CacheConfig& config = sim.config();
    drawPanel(box);
    const float left = box.x + 18, top = box.y + 12, row = top + 22;
    if (sim.trace().empty()) {
        put(small_, c.dim, left, top, "EMPTY TRACE");
        return;
    }

    const bool processed = sim.position() > 0;
    const std::size_t index = focus(sim);
    std::string title = "NEXT REQUEST  (Space steps, P plays)";
    if (processed) title = "REQUEST " + to_string(index + 1) + " OF " + to_string(sim.trace().size());
    if (sim.finished()) title += "  -  end of trace: R restarts, T loads the next one";
    put(small_, c.dim, left, top, title);

    const MemRequest& request = sim.trace()[index];
    const AddressParts parts = config.split(request.address);
    const bool isWrite = request.op == Op::Write;
    float x = put(large_, c.text, left, row,
                   (isWrite ? "WRITE " : "READ  ") + hex(request.address, hexWidth(config.addressBits)));
    if (isWrite) put(small_, c.dim, left, row + 34, "stores " + hex(request.value, 2));
    else if (processed) put(small_, c.dim, left, row + 34, "returns " + hex(sim.history()[index][0].value, 2));

    // The address in binary, one color per field, each labeled underneath.
    const std::string bits = binary(request.address, config.addressBits);
    const unsigned tagBits = config.tagBits(), indexBits = config.indexBits();
    struct Field {
        std::string bits, label;
        ALLEGRO_COLOR color;
    };
    const Field fields[] = {
        {bits.substr(0, tagBits), "tag " + hex(parts.tag, hexWidth(tagBits)), c.tag},
        {bits.substr(tagBits, indexBits), "set " + to_string(parts.index), c.index},
        {bits.substr(tagBits + indexBits), "offset " + to_string(parts.offset), c.offset},
    };
    x += 44;
    for (const Field& field : fields) {
        const float slot = std::max(width(large_, field.bits), width(small_, field.label));
        put(large_, field.color, x + slot / 2, row, field.bits, ALLEGRO_ALIGN_CENTRE);
        put(small_, field.color, x + slot / 2, row + 34, field.label, ALLEGRO_ALIGN_CENTRE);
        x += slot + 18;
    }

    if (!processed) return;
    const float outcomeX = box.x + box.w - 470;
    for (std::size_t i = 0; i < sim.cacheCount(); ++i) {
        const AccessResult& result = sim.history()[index][i];
        const float y = row + toFloat(i) * 26;
        put(body_, c.text, outcomeX, y, sim.cache(i).policyName());
        put(body_, result.hit ? c.hit : c.miss, outcomeX + 56, y, result.hit ? "HIT" : "MISS");
        std::string detail = "set " + to_string(result.setIndex) + ", way " + to_string(result.way);
        if (result.evictedTag) {
            detail += ", evicted tag " + hex(*result.evictedTag, hexWidth(tagBits));
            if (result.wroteBack) detail += " (written back)";
        } else if (!result.hit) {
            detail += ", filled a free line";
        }
        put(small_, result.evictedTag ? c.evict : c.dim, outcomeX + 108, y + 2, detail);
    }
}

// Left column: the request list, the latest request highlighted, hit or miss per policy.
void Renderer::drawTrace(const App& app, Box box) const {
    const Simulator& sim = app.simulator();
    drawPanel(box);
    const float left = box.x + 12, numberRight = left + 30, requestX = left + 40;
    float y = box.y + 10;
    put(small_, c.dim, left, y,
         "TRACE " + to_string(app.traceIndex() + 1) + " OF " + to_string(app.traceCount()) + "  (T: next)");
    put(body_, c.text, left, y + 18, app.trace().name);
    y += 46;

    const std::size_t policies = sim.cacheCount();
    auto policyX = [&](std::size_t p) { return box.x + box.w - 33 - toFloat(policies - 1 - p) * 42; };
    put(small_, c.dim, numberRight, y, "#", ALLEGRO_ALIGN_RIGHT);
    put(small_, c.dim, requestX, y, "request");
    for (std::size_t p = 0; p < policies; ++p) {
        put(small_, c.dim, policyX(p), y, sim.cache(p).policyName(), ALLEGRO_ALIGN_CENTRE);
    }
    y += height(small_) + 4;
    al_draw_line(box.x + 8, y - 2, box.x + box.w - 8, y - 2, c.border, 1);

    // The rows, scrolled so the latest request stays near the middle.
    const float rowHeight = height(body_) + 2;
    const std::size_t total = sim.trace().size(), position = sim.position();
    const std::size_t visible = static_cast<std::size_t>((box.y + box.h - 8 - y) / rowHeight);
    std::size_t first = 0;
    if (total > visible) first = std::min(total - visible, position > visible / 2 ? position - visible / 2 : 0);

    for (std::size_t i = first; i < std::min(total, first + visible); ++i) {
        const float rowY = y + toFloat(i - first) * rowHeight;
        if (i + 1 == position) {
            al_draw_filled_rectangle(box.x + 4, rowY - 1, box.x + box.w - 4, rowY + rowHeight - 1, c.highlight);
        }
        if (i == position) put(body_, c.index, box.x + 6, rowY, ">");
        put(small_, c.faint, numberRight, rowY + 2, to_string(i + 1), ALLEGRO_ALIGN_RIGHT);
        put(body_, i < position ? c.text : c.dim, requestX, rowY, toString(sim.trace()[i]));
        for (std::size_t p = 0; p < policies && i < position; ++p) {
            const bool hit = sim.history()[i][p].hit;
            put(body_, hit ? c.hit : c.miss, policyX(p), rowY, hit ? "H" : "M", ALLEGRO_ALIGN_CENTRE);
        }
    }
}

// One cache: a row per set, its lines four to a row. The set of the current request is lit,
// the line it touched is outlined green (hit) or red (miss), and each full set outlines in
// amber the line its policy evicts next.
void Renderer::drawCache(const App& app, std::size_t cacheIndex, Box box) const {
    const Simulator& sim = app.simulator();
    const Cache& cache = sim.cache(cacheIndex);
    const CacheConfig& config = sim.config();
    drawPanel(box);

    const AccessResult* touched = sim.position() > 0 ? &sim.history()[focus(sim)][cacheIndex] : nullptr;
    const std::size_t litSet = sim.trace().empty() ? config.numSets() : config.split(sim.trace()[focus(sim)].address).index;

    const float left = box.x + 14, right = box.x + box.w - 14;
    float y = box.y + 10;
    put(large_, c.text, left, y, cache.policyName() + " cache");
    put(large_, c.text, right, y, percent(cache.stats().hitRate()) + " hits", ALLEGRO_ALIGN_RIGHT);
    y += 34;
    float x = put(small_, c.text, left, y, "V valid   ");
    x = put(small_, c.tag, x, y, "tag   ");
    x = put(small_, c.dirty, x, y, "D dirty   ");
    x = put(small_, c.offset, x, y, "byte at offset   ");
    put(small_, c.evict, x, y, "next victim");
    y += height(small_) + 8;

    const std::size_t ways = config.associativity, sets = config.numSets();
    const std::size_t columns = std::min(ways, kColumns), subRows = (ways + columns - 1) / columns;
    const float gridX = left + 36, cellWidth = (right - gridX) / toFloat(columns);
    const float cellHeight = std::min(((box.y + box.h - 4 - y) / toFloat(sets) - 6) / toFloat(subRows), 84.0f);
    const float rowHeight = toFloat(subRows) * cellHeight + 6;

    for (std::size_t s = 0; s < sets; ++s) {
        const float rowY = y + toFloat(s) * rowHeight, rowBottom = rowY + rowHeight - 6;
        if (s == litSet) al_draw_filled_rounded_rectangle(box.x + 6, rowY - 2, box.x + box.w - 6, rowBottom + 2, 5, 5, c.highlight);
        put(body_, s == litSet ? c.index : c.dim, left + 2, rowY + 4, "S" + to_string(s));

        // With one way there is no choice to show: the only line is always the victim.
        const std::optional<std::size_t> victim = ways > 1 ? cache.nextVictim(s) : std::nullopt;
        for (std::size_t w = 0; w < ways; ++w) {
            const Box cell{gridX + toFloat(w % columns) * cellWidth + 3, rowY + toFloat(w / columns) * cellHeight + 1,
                           cellWidth - 6, cellHeight - 2};
            const bool isTouched = touched && touched->setIndex == s && touched->way == w;
            drawLine(cache.set(s)[w], config, cell, isTouched ? touched : nullptr, victim && *victim == w);
        }
    }
}

// One cache line: valid bit, tag and dirty flag on top, then as many data bytes as fit.
void Renderer::drawLine(const CacheLine& line, const CacheConfig& config, Box cell, const AccessResult* touched,
                        bool nextVictim) const {
    const float x2 = cell.x + cell.w, y2 = cell.y + cell.h;
    al_draw_filled_rounded_rectangle(cell.x, cell.y, x2, y2, 4, 4, line.valid ? c.validLine : c.emptyLine);
    if (nextVictim) al_draw_rounded_rectangle(cell.x + 4, cell.y + 4, x2 - 4, y2 - 4, 3, 3, c.evict, 1);
    if (touched) al_draw_rounded_rectangle(cell.x + 1, cell.y + 1, x2 - 1, y2 - 1, 4, 4, touched->hit ? c.hit : c.miss, 2);

    const int tagDigits = hexWidth(config.tagBits());
    const float textX = cell.x + 9, top = cell.y + 5;
    if (line.valid) {
        put(body_, c.tag, put(body_, c.text, textX, top, "V1 "), top, hexDigits(line.tag, tagDigits));
        if (line.dirty) put(body_, c.dirty, x2 - 9, top, "D", ALLEGRO_ALIGN_RIGHT);
    } else {
        put(body_, c.faint, textX, top, "V0 " + std::string(static_cast<std::size_t>(tagDigits), '-'));
    }

    const float byteWidth = width(small_, "00 "), y = top + height(body_);
    const std::size_t perRow = std::max<std::size_t>(1, static_cast<std::size_t>((cell.w - 9) / byteWidth));
    const std::size_t rows = static_cast<std::size_t>(std::max(0.0f, (y2 - 3 - y) / height(small_)));
    for (std::size_t b = 0; b < std::min(line.data.size(), rows * perRow); ++b) {
        const bool atOffset = touched && b == touched->offset;
        put(small_, !line.valid ? c.faint : atOffset ? c.offset : c.text, textX + toFloat(b % perRow) * byteWidth,
             y + toFloat(b / perRow) * height(small_), line.valid ? hexDigits(line.data[b], 2) : "--");
    }
}

// Bottom bar: the counters for each policy, and the keys.
void Renderer::drawStats(const App& app, Box box) const {
    const Simulator& sim = app.simulator();
    drawPanel(box);
    const float left = box.x + 18, top = box.y + 12;
    const char* const headings[] = {"Accesses", "Hits", "Misses", "Evictions", "Write-backs", "Hit rate"};
    const float columnRight[] = {170, 240, 320, 420, 530, 620};  // right edge of each column, from `left`

    put(small_, c.dim, left, top, "POLICY");
    for (std::size_t col = 0; col < 6; ++col) {
        put(small_, c.dim, left + columnRight[col], top, headings[col], ALLEGRO_ALIGN_RIGHT);
    }
    for (std::size_t i = 0; i < sim.cacheCount(); ++i) {
        const CacheStats& stats = sim.cache(i).stats();
        const std::string values[] = {to_string(stats.accesses), to_string(stats.hits), to_string(stats.misses),
                                      to_string(stats.evictions), to_string(stats.writeBacks),
                                      percent(stats.hitRate())};
        const float y = top + 20 + toFloat(i) * 22;
        put(body_, c.text, left, y, sim.cache(i).policyName());
        for (std::size_t col = 0; col < 6; ++col) {
            put(body_, c.text, left + columnRight[col], y, values[col], ALLEGRO_ALIGN_RIGHT);
        }
    }

    const double speed = app.stepsPerSecond();
    const std::string state = sim.finished() && sim.position() > 0 ? "finished" : app.playing() ? "playing" : "paused";
    const std::string keys[] = {
        "Space step      P play / pause      Esc quit",
        "Up/Down speed: " + (speed < 1 ? "0.5" : to_string(static_cast<int>(speed))) + "/s, " + state,
        "R reset         T next trace",
    };
    for (std::size_t i = 0; i < 3; ++i) put(small_, c.dim, box.x + box.w - 380, top + toFloat(i) * 21, keys[i]);
}

// ---- Window and keys ----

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
        if (!Renderer::fits(options.config)) {
            throw std::invalid_argument("this cache is too big to draw (try 32 blocks or fewer); cachesim_cli "
                                        "handles any setting");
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
        const Renderer renderer(std::string(CACHESIM_ASSET_DIR) + "/JetBrainsMono-Regular.ttf");
        runWindow(display, *app, renderer);
    }  // the renderer frees its fonts here, while the display still exists

    al_destroy_display(display);
    return 0;
}
