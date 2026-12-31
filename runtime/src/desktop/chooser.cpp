#include "chooser.h"

#include <filesystem>
#include <memory>
#include <mutex>

#include "desktop.h"

namespace desktop::chooser {
namespace {

struct Choice {
    std::mutex mutex;
    bool done = false, opened = false;
    std::vector<std::string> files;
    std::vector<SDL_DialogFileFilter> kinds;
    std::string at;
};

std::shared_ptr<Choice> g_choice;
Chosen g_then;

void SDLCALL chosen(void* data, const char* const* files, int) {
    const std::unique_ptr<std::shared_ptr<Choice>> choice(static_cast<std::shared_ptr<Choice>*>(data));
    std::lock_guard lock((*choice)->mutex);
    (*choice)->opened = files != nullptr;
    for (; files && *files; files++) (*choice)->files.push_back(*files);
    (*choice)->done = true;
}

std::shared_ptr<Choice>* start(const std::vector<SDL_DialogFileFilter>& kinds, SDL_Folder folder, const std::string& name, Chosen then) {
    if (g_choice) return nullptr;
    g_choice = std::make_shared<Choice>();
    g_then = std::move(then);
    windows::keep_shown(true);
    g_choice->kinds = kinds;
    const char* at = SDL_GetUserFolder(folder);
    if (!at) at = SDL_GetUserFolder(SDL_FOLDER_HOME);
    g_choice->at = at ? (std::filesystem::path(at) / name).string() : name;
    return new std::shared_ptr<Choice>(g_choice);
}

}  // namespace

void open(SDL_Window* window, const std::vector<SDL_DialogFileFilter>& kinds, bool many, Chosen then) {
    if (auto* c = start(kinds, SDL_FOLDER_DOWNLOADS, "", std::move(then))) SDL_ShowOpenFileDialog(chosen, c, window, (*c)->kinds.data(), (int)kinds.size(), (*c)->at.c_str(), many);
}

void folder(SDL_Window* window, Chosen then) {
    if (auto* c = start({}, SDL_FOLDER_DOCUMENTS, "", std::move(then))) SDL_ShowOpenFolderDialog(chosen, c, window, (*c)->at.c_str(), false);
}

void save(SDL_Window* window, const std::vector<SDL_DialogFileFilter>& kinds, const std::string& name, Chosen then) {
    if (auto* c = start(kinds, SDL_FOLDER_DOCUMENTS, name, std::move(then))) SDL_ShowSaveFileDialog(chosen, c, window, (*c)->kinds.data(), (int)kinds.size(), (*c)->at.c_str());
}

void tick() {
    if (!g_choice) return;
    {
        std::lock_guard lock(g_choice->mutex);
        if (!g_choice->done) return;
    }
    const auto choice = std::move(g_choice);
    const Chosen then = std::move(g_then);
    g_choice = nullptr;
    windows::keep_shown(false);
    then(choice->opened, choice->files);
}

void forget() {
    if (g_choice) windows::keep_shown(false);
    g_choice = nullptr;
    g_then = nullptr;
}

}  // namespace desktop::chooser
