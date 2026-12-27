#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

#include "../android/game_check.h"
#include "../ui/dialog.h"

namespace desktop {

class FileCheck {
public:
    explicit FileCheck(const std::string& game);
    ~FileCheck();
    void stop() { stop_ = true; }
    bool stopped() const { return stop_; }
    bool finished() const { return finished_; }
    ui::Dialog running() const;
    ui::Dialog result() const;
    static constexpr int kImport = 1;

private:
    std::atomic<bool> stop_{false}, finished_{false};
    std::atomic<uint64_t> done_{0}, total_{0};
    game_check::Result found_;
    std::thread thread_;
};

std::string faults(const game_check::Result& found);

}  // namespace desktop
