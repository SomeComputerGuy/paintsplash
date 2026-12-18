#pragma once
#include <vector>

namespace gfx {

template <typename Pool>
class SetPools {
public:
    Pool current() const { return live_.empty() ? Pool{} : live_.back(); }
    template <typename Create>
    Pool add(Create create) {
        Pool p;
        if (!free_.empty()) {
            p = free_.back();
            free_.pop_back();
        } else {
            p = create();
        }
        live_.push_back(p);
        return p;
    }
    std::vector<Pool> drop() {
        std::vector<Pool> out;
        out.swap(live_);
        return out;
    }
    void reuse(const std::vector<Pool>& reset) { free_.insert(free_.end(), reset.begin(), reset.end()); }

private:
    std::vector<Pool> live_, free_;
};

}
