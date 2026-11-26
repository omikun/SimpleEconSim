#include "trace_writer.hpp"
#include <array>
#include <cmath>
#include <stdexcept>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif

namespace coc {
namespace {
std::string hash(std::string_view text) {
    std::array<unsigned char, 32> digest;
#ifdef __APPLE__
    CC_SHA256(text.data(), text.size(), digest.data());
#else
    SHA256(reinterpret_cast<const unsigned char*>(text.data()), text.size(), digest.data());
#endif
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (auto byte : digest) { result += digits[byte >> 4]; result += digits[byte & 15]; }
    return result;
}
void big_endian(std::ostream& file, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) file.put(char(value >> shift));
}
}
TraceWriter::TraceWriter(const std::string& path) : file(path, std::ios::binary) {
    if (!file) throw std::runtime_error("Cannot create native causal trace");
    file.write("COCTRACE3\n", 10);
}
TraceWriter::~TraceWriter() { if (active) deflateEnd(&stream); }
void TraceWriter::frame(char tag, std::string_view payload) {
    file.put(tag);
    big_endian(file, payload.size());
    big_endian(file, crc32(0, reinterpret_cast<const Bytef*>(payload.data()), payload.size()));
    file.write(payload.data(), payload.size());
    if (!file) throw std::runtime_error("Native trace write failed");
}
void TraceWriter::append(std::string_view payload) {
    if (payload.size() > 1024 * 1024) throw std::runtime_error("Native trace record exceeds limit");
    if (!active || block_count >= 256) {
        if (active) deflateEnd(&stream);
        stream = {};
        if (deflateInit2(&stream, 1, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            throw std::runtime_error("Cannot initialize native trace compression");
        active = true;
        block_count = 0;
        frame('S', {});
    }
    std::string encoded(payload);
    encoded += '\n';
    std::string compressed;
    std::array<char, 16384> buffer;
    stream.next_in = reinterpret_cast<Bytef*>(encoded.data());
    stream.avail_in = encoded.size();
    do {
        stream.next_out = reinterpret_cast<Bytef*>(buffer.data());
        stream.avail_out = buffer.size();
        int status = deflate(&stream, Z_SYNC_FLUSH);
        if (status != Z_OK) throw std::runtime_error("Native trace compression failed");
        compressed.append(buffer.data(), buffer.size() - stream.avail_out);
    } while (stream.avail_in || stream.avail_out == 0);
    frame('D', compressed);
    digest = hash(digest + std::string(payload));
    ++block_count;
    ++count;
}
void TraceWriter::checkpoint(uint64_t turn) {
    append("{\"count_before\":" + std::to_string(count) + ",\"kind\":\"turn_checkpoint\",\"record_class\":\"audit\",\"sha256_before\":\""
           + digest + "\",\"turn\":" + std::to_string(turn) + "}");
    file.flush();
    if (!file) throw std::runtime_error("Native trace flush failed");
}
void TraceWriter::close() {
    file.close();
    if (!file) throw std::runtime_error("Native trace close failed");
}
RecordWriter::RecordWriter(const std::string& path, std::string_view name)
    : enabled(!path.empty()), phase(name) {
    if (!enabled) return;
    json.open(path);
    if (!json) throw std::runtime_error("Cannot create native phase evidence");
    trace = std::make_unique<TraceWriter>(path + ".ctr");
    trace->append("{\"record_class\":\"metadata\",\"schema_version\":1,\"phase\":\"" + phase + "\"}");
    line.reserve(4096);
}
RecordWriter& RecordWriter::operator<<(std::string_view text) {
    if (!enabled) return *this;
    for (char value : text) {
        if (value == '\n') finish_line();
        else line += value;
    }
    return *this;
}
RecordWriter& RecordWriter::operator<<(double value) {
    if (!enabled) return *this;
    if (!std::isfinite(value)) throw std::runtime_error("Nonfinite native trace value");
    char text[64];
    auto end = std::to_chars(text, text + sizeof(text), value, std::chars_format::general, 17);
    if (end.ec != std::errc()) throw std::runtime_error("Native trace number conversion failed");
    return *this << std::string_view(text, end.ptr - text);
}
void RecordWriter::finish_line() {
    uint64_t current = 0;
    constexpr std::string_view prefix = "{\"turn\":";
    if (line.compare(0, prefix.size(), prefix) == 0) {
        auto parsed = std::from_chars(line.data() + prefix.size(), line.data() + line.size(), current);
        if (parsed.ec != std::errc()) throw std::runtime_error("Invalid native trace turn");
    }
    if (started && current != turn) trace->checkpoint(turn);
    turn = current;
    started = true;
    ++sequence;
    json << line << '\n';
    if (!json) throw std::runtime_error("Native evidence write failed");
    trace->append("{\"event_id\":\"native:" + phase + ":" + std::to_string(sequence)
                  + "\",\"inputs\":" + line + ",\"kind\":\"native_phase_record\",\"phase\":\"" + phase
                  + "\",\"record_class\":\"calculation\",\"sequence\":" + std::to_string(sequence)
                  + ",\"turn\":" + std::to_string(turn) + "}");
    line.clear();
}
void RecordWriter::close() {
    if (!enabled) return;
    if (!line.empty()) throw std::runtime_error("Unterminated native evidence record");
    if (started) trace->checkpoint(turn);
    trace->close();
    json.close();
    if (!json) throw std::runtime_error("Native evidence close failed");
}
RecordWriter::operator bool() const { return !enabled || bool(json); }
}
