#pragma once

#include <array>
#include <string>
#include <vector>

#include "UnityEngine/Color.hpp"
#include "UnityEngine/Pose.hpp"

namespace AccSaberQLite::Replay {

struct Frame {
    float time;
    UnityEngine::Pose left;
    UnityEngine::Pose right;
    UnityEngine::Pose head;
    float jumpDistance;
    float playerHeight;
};

struct Recording {
    std::vector<Frame> frames;
    bool leftHanded = false;
    bool hasBoostColors = false;
    std::array<UnityEngine::Color, 9> colors;
};

std::string Encode(Recording const& recording, std::string const& hsvConfig);

}
