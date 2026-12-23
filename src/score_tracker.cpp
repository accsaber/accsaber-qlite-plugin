#include "qlite/score_tracker.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

#include "main.hpp"
#include "qlite/accsaber_api.hpp"

#include "custom-types/shared/delegate.hpp"
#include "fmt/chrono.h"
#include "metacore/shared/game.hpp"

#include "GlobalNamespace/AudioTimeSyncController.hpp"
#include "GlobalNamespace/BadCutScoringElement.hpp"
#include "GlobalNamespace/BasicBeatmapObjectManager.hpp"
#include "GlobalNamespace/BeatmapCharacteristicSO.hpp"
#include "GlobalNamespace/BeatmapKey.hpp"
#include "GlobalNamespace/BeatmapLevel.hpp"
#include "GlobalNamespace/BeatmapObjectManager.hpp"
#include "GlobalNamespace/ColorScheme.hpp"
#include "GlobalNamespace/CutScoreBuffer.hpp"
#include "GlobalNamespace/GamePause.hpp"
#include "GlobalNamespace/GameplayCoreInstaller.hpp"
#include "GlobalNamespace/GameplayCoreSceneSetupData.hpp"
#include "GlobalNamespace/GameplayModifiers.hpp"
#include "GlobalNamespace/GoodCutScoringElement.hpp"
#include "GlobalNamespace/IReadonlyBeatmapData.hpp"
#include "GlobalNamespace/LevelCompletionResults.hpp"
#include "GlobalNamespace/MissScoringElement.hpp"
#include "GlobalNamespace/NoteController.hpp"
#include "GlobalNamespace/NoteCutInfo.hpp"
#include "GlobalNamespace/NoteData.hpp"
#include "GlobalNamespace/OVRPlugin.hpp"
#include "GlobalNamespace/ObstacleController.hpp"
#include "GlobalNamespace/ObstacleData.hpp"
#include "GlobalNamespace/PauseMenuManager.hpp"
#include "GlobalNamespace/PlayerHeadAndObstacleInteraction.hpp"
#include "GlobalNamespace/PlayerHeightDetector.hpp"
#include "GlobalNamespace/PlayerSpecificSettings.hpp"
#include "GlobalNamespace/PlayerTransforms.hpp"
#include "GlobalNamespace/PracticeSettings.hpp"
#include "GlobalNamespace/SaberSwingRating.hpp"
#include "GlobalNamespace/ScoreController.hpp"
#include "GlobalNamespace/ScoreModel.hpp"
#include "GlobalNamespace/ScoringElement.hpp"
#include "GlobalNamespace/StandardLevelScenesTransitionSetupDataSO.hpp"
#include "GlobalNamespace/VariableMovementDataProvider.hpp"
#include "System/Action_1.hpp"
#include "UnityEngine/Time.hpp"

using namespace GlobalNamespace;
using UnityEngine::Vector3;

namespace AccSaberQLite::Tracker {

namespace {

constexpr int MIN_TOTAL_NOTES = 115;
constexpr float MAX_FRAMES_PER_SECOND = 120.0f;
constexpr std::string_view CUSTOM_LEVEL_PREFIX = "custom_level_";

bool tracking = false;
int totalNotes = 0;
int notes = 0;
int misses = 0;
int badCuts = 0;
int bombHits = 0;
int streak115 = 0;
int current115Streak = 0;
float pausedAt = 0.0f;
float playerHeight = 0.0f;
std::vector<API::NoteInfo> noteInfo;
std::vector<API::WallInfo> wallInfo;
std::vector<API::PauseInfo> pauseInfo;
Replay::Recording recording;
AudioTimeSyncController* audio = nullptr;
VariableMovementDataProvider* movement = nullptr;

bool AtEndsOfMap() {
    return notes == 0 || notes == totalNotes;
}

void ResetState() {
    tracking = false;
    totalNotes = 0;
    notes = 0;
    misses = 0;
    badCuts = 0;
    bombHits = 0;
    streak115 = 0;
    current115Streak = 0;
    noteInfo.clear();
    wallInfo.clear();
    pauseInfo.clear();
    recording = {};
}

Vector3 Forward(UnityEngine::Quaternion const& rotation) {
    return {
            2.0f * (rotation.x * rotation.z + rotation.w * rotation.y),
            2.0f * (rotation.y * rotation.z - rotation.w * rotation.x),
            1.0f - 2.0f * (rotation.x * rotation.x + rotation.y * rotation.y),
    };
}

float OffsetFromCenter(NoteCutInfo const& cut) {
    Vector3 rightOfSwing = Vector3::Cross(cut.saberDir, Forward(cut.worldRotation));
    float distance = std::copysign(cut.cutDistanceToCenter,
            Vector3::Dot(Vector3::op_Subtraction(cut.cutPoint, cut.notePosition), cut.cutNormal));
    return Vector3::Dot(cut.cutNormal, rightOfSwing) < 0.0f ? -distance : distance;
}

std::array<UnityEngine::Color, 9> ColorsOf(ColorScheme* scheme) {
    return {
            scheme->saberAColor, scheme->saberBColor, scheme->obstaclesColor,
            scheme->environmentColor0, scheme->environmentColor1, scheme->environmentColorW,
            scheme->environmentColor0Boost, scheme->environmentColor1Boost, scheme->environmentColorWBoost,
    };
}

API::CutInfo CutInfoOf(CutScoreBuffer* buffer) {
    NoteCutInfo cut = buffer->noteCutInfo;
    return {
            .preSwingValue = buffer->beforeCutScore,
            .preSwingMax = buffer->noteScoreDefinition->maxBeforeCutScore,
            .accValue = buffer->centerDistanceCutScore,
            .postSwingValue = buffer->afterCutScore,
            .postSwingMax = buffer->noteScoreDefinition->maxAfterCutScore,
            .offset = OffsetFromCenter(cut) * 1000.0f,
            .angle = cut.cutDirDeviation,
            .preSwingAngle = buffer->beforeCutSwingRating * SaberSwingRating::kBeforeCutAngleFor1Rating,
            .postSwingAngle = buffer->afterCutSwingRating * SaberSwingRating::kAfterCutAngleFor1Rating,
            .timing = std::lround(cut.timeDeviation * 1000.0f),
            .speed = std::lround(cut.saberSpeed * 100.0f),
    };
}

API::NoteInfo NoteInfoOf(NoteData* noteData, API::ScoreType scoreType) {
    return {
            .scoreType = scoreType,
            .hand = noteData->colorType == ColorType::ColorA ? 0 : 1,
            .beat = noteData->beat,
            .posX = noteData->lineIndex,
            .posY = noteData->noteLineLayer.value__,
    };
}

void OnScoringElementFinished(ScoringElement* element) {
    if (!tracking || !element) return;

    NoteData* noteData = element->noteData;
    if (!noteData || noteData->gameplayType == NoteData_GameplayType::Bomb ||
            noteData->gameplayType == NoteData_GameplayType::BurstSliderElement ||
            noteData->scoringType == NoteData_ScoringType::Ignore) {
        return;
    }

    notes++;

    API::NoteInfo note = NoteInfoOf(noteData, API::ScoreType::Normal);
    note.maxScore = element->maxPossibleCutScore;
    if (il2cpp_utils::try_cast<MissScoringElement>(element)) {
        misses++;
        note.scoreType = API::ScoreType::Miss;
    } else if (il2cpp_utils::try_cast<BadCutScoringElement>(element)) {
        badCuts++;
        note.scoreType = API::ScoreType::BadCut;
    } else if (auto goodCut = il2cpp_utils::try_cast<GoodCutScoringElement>(element)) {
        note.cutInfo = CutInfoOf((*goodCut)->_cutScoreBuffer);
    }
    noteInfo.push_back(note);

    if (element->cutScore == 115) {
        current115Streak++;
    } else {
        streak115 = std::max(streak115, current115Streak);
        current115Streak = 0;
    }
}

void OnWallHit(UnityW<ObstacleController> obstacle) {
    if (!tracking || AtEndsOfMap()) return;

    ObstacleData* wall = obstacle->obstacleData;
    float progress = wall->duration > 0.0f ? (audio->songTime - wall->time) / wall->duration : 0.0f;
    wallInfo.push_back({
            .beat = std::lerp(wall->beat, wall->endBeat, progress),
            .posX = wall->lineIndex,
            .posY = wall->lineLayer.value__,
            .width = wall->width,
    });
}

std::string HeadsetName() {
    switch (OVRPlugin::GetSystemHeadsetType()) {
        case OVRPlugin::SystemHeadset::Oculus_Quest:
            return "Oculus Quest";
        case OVRPlugin::SystemHeadset::Oculus_Quest_2:
            return "Oculus Quest 2";
        case OVRPlugin::SystemHeadset::Meta_Quest_Pro:
            return "Meta Quest Pro";
        case OVRPlugin::SystemHeadset::Meta_Quest_3:
            return "Meta Quest 3";
        default:
            return "Oculus Quest";
    }
}

std::vector<std::string> ModifierCodes(GameplayModifiers* mods, bool failed) {
    std::vector<std::string> codes;
    if (!mods) return codes;
    if (mods->noFailOn0Energy && failed) codes.emplace_back("NF");
    if (mods->enabledObstacleType == GameplayModifiers_EnabledObstacleType::NoObstacles) codes.emplace_back("NO");
    if (mods->noBombs) codes.emplace_back("NB");
    switch (mods->songSpeed) {
        case GameplayModifiers_SongSpeed::Slower:
            codes.emplace_back("SS");
            break;
        case GameplayModifiers_SongSpeed::Faster:
            codes.emplace_back("FS");
            break;
        case GameplayModifiers_SongSpeed::SuperFast:
            codes.emplace_back("SF");
            break;
        default:
            break;
    }
    if (mods->ghostNotes) codes.emplace_back("GN");
    if (mods->disappearingArrows) codes.emplace_back("DA");
    if (mods->proMode) codes.emplace_back("PM");
    if (mods->smallCubes) codes.emplace_back("SC");
    if (mods->instaFail) codes.emplace_back("IF");
    return codes;
}

std::string DifficultyName(int difficulty) {
    switch (difficulty) {
        case 0: return "EASY";
        case 1: return "NORMAL";
        case 2: return "HARD";
        case 3: return "EXPERT";
        case 4: return "EXPERT_PLUS";
        default: return "";
    }
}

std::string ExtractHash(StringW levelId) {
    std::string id = static_cast<std::string>(levelId);
    std::transform(id.begin(), id.end(), id.begin(),
            [](unsigned char c) { return std::tolower(c); });
    if (!id.starts_with(CUSTOM_LEVEL_PREFIX)) return "";
    return id.substr(CUSTOM_LEVEL_PREFIX.size());
}

API::EndType EndTypeOf(LevelCompletionResults* results) {
    if (results->levelEndAction == LevelCompletionResults_LevelEndAction::Restart) return API::EndType::Restart;
    if (results->levelEndAction == LevelCompletionResults_LevelEndAction::Quit) return API::EndType::Quit;
    if (results->levelEndStateType == LevelCompletionResults_LevelEndStateType::Failed) return API::EndType::Failed;
    return API::EndType::Completed;
}

void FinishAndSubmit(StandardLevelScenesTransitionSetupDataSO* transition,
        LevelCompletionResults* results) {
    if (!tracking || !results) return;
    tracking = false;

    if (transition->practiceSettings) {
        PaperLogger.info("No submit: practice mode");
        return;
    }
    std::string gameMode = static_cast<std::string>(transition->gameMode);
    if (gameMode != "Solo") {
        PaperLogger.info("No submit: game mode {} is not allowed", gameMode);
        return;
    }
    if (MetaCore::Game::IsScoreSubmissionDisabled()) {
        PaperLogger.info("No submit: score submission disabled by another mod");
        return;
    }
    if (totalNotes < MIN_TOTAL_NOTES || notes > totalNotes) {
        PaperLogger.info("No submit: note counts out of bounds ({}/{})", notes, totalNotes);
        return;
    }
    int multipliedScore = results->multipliedScore;
    if (multipliedScore <= 0) {
        PaperLogger.info("No submit: score was 0");
        return;
    }

    if (!transition->beatmapLevel || !transition->beatmapKey.beatmapCharacteristic ||
            !transition->gameplayModifiers) {
        PaperLogger.warn("No submit: transition data incomplete");
        return;
    }
    std::string hash = ExtractHash(transition->beatmapLevel->levelID);
    if (hash.empty()) {
        PaperLogger.info("No submit: not a custom level");
        return;
    }
    std::string difficulty = DifficultyName(transition->beatmapKey.difficulty.value__);
    if (difficulty.empty()) {
        PaperLogger.warn("No submit: unknown difficulty value");
        return;
    }
    std::string characteristic =
            static_cast<std::string>(transition->beatmapKey.beatmapCharacteristic->serializedName);

    bool failed = results->energy <= 0.0f && transition->gameplayModifiers->noFailOn0Energy;
    bool partial = results->levelEndAction != LevelCompletionResults_LevelEndAction::None ||
            results->levelEndStateType != LevelCompletionResults_LevelEndStateType::Cleared;

    streak115 = std::max(streak115, current115Streak);

    API::ScorePayload payload;
    payload.scoreNoMods = static_cast<uint32_t>(multipliedScore);
    payload.maxCombo = results->maxCombo;
    payload.badCuts = badCuts;
    payload.misses = misses;
    payload.wallHits = wallInfo.size();
    payload.bombHits = bombHits;
    payload.pauses = pauseInfo.size();
    payload.streak115 = streak115;
    payload.hmd = HeadsetName();
    payload.timeSet = fmt::format("{:%FT%TZ}",
            std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    payload.modifierCodes = ModifierCodes(transition->gameplayModifiers, failed);
    payload.partial = partial;
    payload.totalNotes = totalNotes;
    payload.endType = EndTypeOf(results);
    payload.finishedTime = std::round(results->endSongTime);
    payload.noteInfo = std::move(noteInfo);
    payload.wallInfo = std::move(wallInfo);
    payload.pauseInfo = std::move(pauseInfo);
    payload.replay = std::move(recording);

    API::ComputeModifierMultiplier(payload.modifierCodes,
            [payload = std::move(payload), hash = std::move(hash), difficulty = std::move(difficulty),
                    characteristic = std::move(characteristic),
                    multipliedScore](std::optional<double> multiplier) mutable {
                if (!multiplier.has_value()) {
                    PaperLogger.error("No submit: modifier multipliers unavailable");
                    return;
                }
                payload.score = static_cast<uint32_t>(
                        std::lround(static_cast<double>(multipliedScore) * *multiplier));
                API::ResolveMapDifficulty(hash, difficulty, characteristic,
                        [payload = std::move(payload)](std::optional<std::string> difficultyId) mutable {
                            if (!difficultyId.has_value()) {
                                PaperLogger.info("No submit: map difficulty not known to AccSaber");
                                return;
                            }
                            payload.mapDifficultyId = std::move(*difficultyId);
                            API::SubmitScore(std::move(payload), [](bool ok) {
                                if (!ok) PaperLogger.warn("Score submission did not succeed");
                            });
                        });
            });
}

}

MAKE_HOOK_MATCH(QLite_GameplayCoreInstall, &GameplayCoreInstaller::InstallBindings, void,
        GameplayCoreInstaller* self) {
    QLite_GameplayCoreInstall(self);

    ResetState();
    auto sceneSetupData = self->_sceneSetupData;
    if (!sceneSetupData || !sceneSetupData->transformedBeatmapData) return;

    totalNotes = sceneSetupData->transformedBeatmapData->get_cuttableNotesCount();
    noteInfo.reserve(totalNotes);
    recording.leftHanded = sceneSetupData->playerSpecificSettings->leftHanded;
    playerHeight = sceneSetupData->playerSpecificSettings->playerHeight;
    recording.hasBoostColors = sceneSetupData->colorScheme->supportsEnvironmentColorBoost;
    recording.colors = ColorsOf(sceneSetupData->colorScheme);
    tracking = true;
}

MAKE_HOOK_MATCH(QLite_PlayerHeightLateUpdate, &PlayerHeightDetector::LateUpdate, void,
        PlayerHeightDetector* self) {
    QLite_PlayerHeightLateUpdate(self);
    playerHeight = self->playerHeight;
}

MAKE_HOOK_MATCH(QLite_ScoreControllerStart, &ScoreController::Start, void, ScoreController* self) {
    QLite_ScoreControllerStart(self);
    if (!tracking) return;

    audio = self->_audioTimeSyncController;
    movement = static_cast<BasicBeatmapObjectManager*>(self->_beatmapObjectManager)->_variableMovementDataProvider;
    recording.frames.reserve(static_cast<std::size_t>(audio->songLength * MAX_FRAMES_PER_SECOND));

    auto scoreDelegate = custom_types::MakeDelegate<System::Action_1<ScoringElement*>*>(
            std::function<void(ScoringElement*)>(OnScoringElementFinished));
    self->add_scoringForNoteFinishedEvent(scoreDelegate);

    auto wallDelegate = custom_types::MakeDelegate<System::Action_1<UnityW<ObstacleController>>*>(
            std::function<void(UnityW<ObstacleController>)>(OnWallHit));
    self->_playerHeadAndObstacleInteraction->add_headDidEnterObstacleEvent(wallDelegate);
}

MAKE_HOOK_MATCH(QLite_ScoreControllerLateUpdate, &ScoreController::LateUpdate, void, ScoreController* self) {
    QLite_ScoreControllerLateUpdate(self);
    if (!tracking || audio->state != AudioTimeSyncController_State::Playing) return;

    auto& frames = recording.frames;
    if (!frames.empty() && audio->songTime <= frames.back().time) return;

    PlayerTransforms* player = self->_playerHeadAndObstacleInteraction->_playerTransforms;
    frames.push_back({
            audio->songTime,
            {player->leftHandPseudoLocalPos, player->leftHandPseudoLocalRot},
            {player->rightHandPseudoLocalPos, player->rightHandPseudoLocalRot},
            {player->headPseudoLocalPos, player->headPseudoLocalRot},
            movement->jumpDistance,
            playerHeight,
    });
}

MAKE_HOOK_MATCH(QLite_BombCut, &BeatmapObjectManager::HandleNoteControllerNoteWasCut, void,
        BeatmapObjectManager* self, NoteController* noteController,
        ByRef<NoteCutInfo> noteCutInfo) {
    QLite_BombCut(self, noteController, noteCutInfo);

    if (!tracking || AtEndsOfMap()) return;
    if (!noteController->noteData ||
            noteController->noteData->gameplayType != NoteData_GameplayType::Bomb) {
        return;
    }
    bombHits++;
    noteInfo.push_back(NoteInfoOf(noteController->noteData, API::ScoreType::Bomb));
}

MAKE_HOOK_MATCH(QLite_Pause, &GamePause::Pause, void, GamePause* self) {
    bool wasPaused = self->_pause;
    QLite_Pause(self);
    if (!wasPaused) pausedAt = UnityEngine::Time::get_realtimeSinceStartup();
}

MAKE_HOOK_MATCH(QLite_Unpause, &PauseMenuManager::HandleResumeFromPauseAnimationDidFinish, void,
        PauseMenuManager* self) {
    QLite_Unpause(self);
    if (!tracking || AtEndsOfMap()) return;
    pauseInfo.push_back({audio->songTime, UnityEngine::Time::get_realtimeSinceStartup() - pausedAt});
}

MAKE_HOOK_MATCH(QLite_LevelFinish, &StandardLevelScenesTransitionSetupDataSO::Finish, void,
        StandardLevelScenesTransitionSetupDataSO* self, LevelCompletionResults* levelCompletionResults) {
    QLite_LevelFinish(self, levelCompletionResults);
    FinishAndSubmit(self, levelCompletionResults);
}

void InstallHooks() {
    INSTALL_HOOK(PaperLogger, QLite_GameplayCoreInstall);
    INSTALL_HOOK(PaperLogger, QLite_PlayerHeightLateUpdate);
    INSTALL_HOOK(PaperLogger, QLite_ScoreControllerStart);
    INSTALL_HOOK(PaperLogger, QLite_ScoreControllerLateUpdate);
    INSTALL_HOOK(PaperLogger, QLite_BombCut);
    INSTALL_HOOK(PaperLogger, QLite_Pause);
    INSTALL_HOOK(PaperLogger, QLite_Unpause);
    INSTALL_HOOK(PaperLogger, QLite_LevelFinish);
}

}
