#include "qlite/replay.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <zlib.h>

using UnityEngine::Quaternion;

namespace AccSaberQLite::Replay {

namespace {

constexpr float STEP = 0.0001f;
constexpr std::size_t CHANNELS = 24;
constexpr uint8_t NO_HSV_CONFIG = 0;
constexpr uint8_t QUEST_HSV_CONFIG = 2;
constexpr std::string_view HEADER = "RACC\x01";

Quaternion AlignedWith(Quaternion const& reference, Quaternion const& rotation) {
    float dot = reference.x * rotation.x + reference.y * rotation.y + reference.z * rotation.z +
            reference.w * rotation.w;
    if (dot >= 0.0f) return rotation;
    return {-rotation.x, -rotation.y, -rotation.z, -rotation.w};
}

std::array<float, CHANNELS> Channels(Frame const& frame) {
    auto const& [time, left, right, head, jumpDistance, playerHeight] = frame;
    return {
            time,
            left.position.x, left.position.y, left.position.z,
            left.rotation.x, left.rotation.y, left.rotation.z, left.rotation.w,
            right.position.x, right.position.y, right.position.z,
            right.rotation.x, right.rotation.y, right.rotation.z, right.rotation.w,
            head.position.x, head.position.y, head.position.z,
            head.rotation.x, head.rotation.y, head.rotation.z, head.rotation.w,
            jumpDistance, playerHeight,
    };
}

template <typename T>
void AppendBytes(std::string& out, T value) {
    out.append(reinterpret_cast<char const*>(&value), sizeof(value));
}

std::string Deflate(std::string& content) {
    z_stream stream{};
    deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    std::string compressed(deflateBound(&stream, content.size()), '\0');
    stream.next_in = reinterpret_cast<Bytef*>(content.data());
    stream.avail_in = content.size();
    stream.next_out = reinterpret_cast<Bytef*>(compressed.data());
    stream.avail_out = compressed.size();
    deflate(&stream, Z_FINISH);
    compressed.resize(stream.total_out);
    deflateEnd(&stream);
    return compressed;
}

}

std::string Encode(Recording const& recording, std::string const& hsvConfig) {
    std::size_t count = recording.frames.size();
    std::array<std::string, CHANNELS> residuals;
    std::array<std::string, CHANNELS> overflow;
    std::array<int32_t, CHANNELS> previous{};
    std::array<int32_t, CHANNELS> beforePrevious{};
    Frame frame;

    for (std::size_t i = 0; i < count; i++) {
        Frame next = recording.frames[i];
        if (i > 0) {
            next.left.rotation = AlignedWith(frame.left.rotation, next.left.rotation);
            next.right.rotation = AlignedWith(frame.right.rotation, next.right.rotation);
            next.head.rotation = AlignedWith(frame.head.rotation, next.head.rotation);
        }
        frame = next;
        std::array<float, CHANNELS> values = Channels(frame);

        for (std::size_t c = 0; c < CHANNELS; c++) {
            int32_t value = std::lrint(values[c] / STEP);
            int32_t residual = value - (i < 2 ? previous[c] : 2 * previous[c] - beforePrevious[c]);
            uint32_t zigzag = (static_cast<uint32_t>(residual) << 1) ^ static_cast<uint32_t>(residual >> 31);

            residuals[c].push_back(static_cast<char>(std::min(zigzag, 255u)));
            if (zigzag >= 255) overflow[c].append(reinterpret_cast<char const*>(&zigzag), 3);

            beforePrevious[c] = previous[c];
            previous[c] = value;
        }
    }

    std::string content;
    AppendBytes(content, static_cast<int32_t>(count));
    AppendBytes(content, recording.leftHanded);
    AppendBytes(content, recording.hasBoostColors);
    AppendBytes(content, recording.colors);
    for (std::string const& channel : residuals) content += channel;
    for (std::string const& channel : overflow) content += channel;
    AppendBytes(content, hsvConfig.empty() ? NO_HSV_CONFIG : QUEST_HSV_CONFIG);
    content += hsvConfig;
    return std::string(HEADER) + Deflate(content);
}

}
