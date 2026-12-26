#pragma once
#include <memory>
#include <string>

#include "stage.h"
#include "update_load.h"

namespace desktop::updater {

inline constexpr const char *kAuto = "auto_update", *kPre = "update_pre", *kPage = "https://github.com/SomeComputerGuy/paintsplash/releases";

bool offered();
void use(const std::string& data);
void clean_up();

enum class Next { Play, Restart, Quit };
Next at_start(Stage& stage, const windows::Options& options, const std::string& game);

class Search {
public:
    explicit Search(bool pre);
    ~Search();
    bool finished() const;
    void go_on_alone();
    update_load::Check result();

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

bool can_install();
std::string title(const update::Release& release);
std::string about(const update::Release& release);
void install_at_restart(const update::Release& release);

}  // namespace desktop::updater
