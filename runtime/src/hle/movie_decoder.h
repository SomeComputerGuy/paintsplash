#pragma once
#include <cstdint>
#include <memory>
#include <vector>

struct MoviePicture {
    uint32_t width = 0, height = 0;
    int64_t pts = 0;
    const uint8_t* planes[3] = {};
    int strides[3] = {};
};

class MovieDecoder {
  public:
    static std::unique_ptr<MovieDecoder> open(const std::vector<uint8_t>& head);
    virtual ~MovieDecoder() = default;
    virtual bool feed(const std::vector<uint8_t>& unit, int64_t pts) = 0;
    virtual void finish() = 0;
    virtual bool next(MoviePicture& out) = 0;
};
