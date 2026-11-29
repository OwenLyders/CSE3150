#pragma once

#include "core/Options.h"
#include "core/Simulator.h"
#include "core/Trace.h"

#include <algorithm>
#include <memory>

// What the user can ask for. main.cpp maps keys to these.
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
