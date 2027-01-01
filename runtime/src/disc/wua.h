#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace disc {

class Archive {
public:
    bool open(int fd, std::string& err);
    std::string title_id() const { return titleId_; }

    struct File {
        std::string path;
        uint64_t offset, size;
    };
    const std::vector<File>& files() const { return files_; }
    uint64_t space() const;
    bool matches(const std::string& checkpoint) const;

    bool extract(const std::string& outDir, const std::function<bool(uint64_t, uint64_t)>& progress, std::string& err, const std::string& checkpoint = "");
    bool extract_some(const std::string& outDir, const std::function<bool(const std::string&)>& want, const std::function<bool()>& stop) const;

private:
    struct Node {
        bool file;
        std::string name;
        uint64_t a, b;  // file: offset, size; directory: first child, count
    };
    struct Visited {
        std::vector<bool> nodes;  // a second time only in a damaged tree, which may have no end
        size_t left;              // for the paths
    };
    bool read(uint64_t offset, void* out, size_t n) const;
    // the file position and stored size of data block `i`
    bool block_at(uint64_t i, uint64_t& pos, uint32_t& size) const;
    bool collect(const std::vector<Node>& tree, uint32_t dir, const std::string& prefix, int depth, Visited& visited);

    int fd_ = -1;
    uint64_t dataOffset_ = 0, dataSize_ = 0;
    uint64_t fileSize_ = 0;
    uint8_t hash_[32] = {};
    std::vector<uint8_t> records_;
    std::string titleId_;
    std::vector<File> files_;
    std::vector<uint64_t> blocks_;
};

}  // namespace disc
