#pragma once

#include "App.h"

#include <allegro5/allegro_font.h>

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
