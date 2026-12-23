#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "qlite/replay.hpp"

namespace AccSaberQLite::API {

enum class ScoreType { Normal, Miss, BadCut, Bomb };
enum class EndType { Completed, Restart, Quit, Failed };

struct CutInfo {
    int preSwingValue = 0;
    int preSwingMax = 0;
    int accValue = 0;
    int postSwingValue = 0;
    int postSwingMax = 0;
    float offset = 0.0f;
    float angle = 0.0f;
    float preSwingAngle = 0.0f;
    float postSwingAngle = 0.0f;
    long timing = 0;
    long speed = 0;
};

struct NoteInfo {
    ScoreType scoreType = ScoreType::Normal;
    int hand = 0;
    int maxScore = 0;
    float beat = 0.0f;
    int posX = 0;
    int posY = 0;
    std::optional<CutInfo> cutInfo;
};

struct WallInfo {
    float beat = 0.0f;
    int posX = 0;
    int posY = 0;
    int width = 0;
};

struct PauseInfo {
    float time = 0.0f;
    float duration = 0.0f;
};

struct ScorePayload {
    std::string mapDifficultyId;
    uint32_t score = 0;
    uint32_t scoreNoMods = 0;
    std::optional<int> maxCombo;
    std::optional<int> badCuts;
    std::optional<int> misses;
    std::optional<int> wallHits;
    std::optional<int> bombHits;
    std::optional<int> pauses;
    std::optional<int> streak115;
    std::string hmd;
    std::string timeSet;
    std::vector<std::string> modifierCodes;
    bool partial = false;
    int totalNotes = 0;
    EndType endType = EndType::Completed;
    float finishedTime = 0.0f;
    std::vector<NoteInfo> noteInfo;
    std::vector<WallInfo> wallInfo;
    std::vector<PauseInfo> pauseInfo;
    Replay::Recording replay;
};

bool HasSession();
void EnsureSessionFromMainThread();
void SubmitScore(ScorePayload payload, std::function<void(bool)> onDone);

void ComputeModifierMultiplier(std::vector<std::string> codes, std::function<void(std::optional<double>)> onDone);
void ResolveMapDifficulty(std::string songHash, std::string difficulty, std::string characteristic,
        std::function<void(std::optional<std::string>)> onDone);

}
