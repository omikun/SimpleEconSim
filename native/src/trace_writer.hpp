#pragma once
#include <fstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <charconv>
#include <memory>
#include <zlib.h>

namespace coc {
class TraceWriter {
public:
    explicit TraceWriter(const std::string& path);
    ~TraceWriter();
    void append(std::string_view payload);
    void checkpoint(uint64_t turn);
    void close();
    uint64_t count = 0;
private:
    std::ofstream file;
    z_stream stream{};
    bool active = false;
    unsigned block_count = 0;
    std::string digest = std::string(64, '0');
    void frame(char tag, std::string_view payload);
};

class RecordWriter {
public:
    RecordWriter(const std::string& path, std::string_view phase);
    RecordWriter& operator<<(std::string_view text);
    RecordWriter& operator<<(const char* text) { return enabled ? *this << std::string_view(text) : *this; }
    RecordWriter& operator<<(char value) { return enabled ? *this << std::string_view(&value, 1) : *this; }
    RecordWriter& operator<<(double value);
    template<class T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
    RecordWriter& operator<<(T value) {
        if (!enabled) return *this;
        char digits[32];
        auto end = std::to_chars(digits, digits + sizeof(digits), value);
        return *this << std::string_view(digits, end.ptr - digits);
    }
    void close();
    explicit operator bool() const;
    uint64_t records() const { return sequence; }
private:
    bool enabled = true;
    std::ofstream json;
    std::unique_ptr<TraceWriter> trace;
    std::string phase, line;
    uint64_t turn = 0, sequence = 0;
    bool started = false;
    void finish_line();
};
}
