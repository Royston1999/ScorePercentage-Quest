#include "MultiplayerHooks.hpp"

#include "metacore/shared/game.hpp"

#include "GlobalNamespace/AudioTimeSyncController.hpp"
#include "GlobalNamespace/GameplayModifiers.hpp"
#include "GlobalNamespace/IConnectedPlayer.hpp"
#include "GlobalNamespace/LevelCompletionResults.hpp"
#include "GlobalNamespace/MultiplayerScoreDiffText.hpp"
#include "GlobalNamespace/MultiplayerConnectedPlayerSongTimeSyncController.hpp"
#include "GlobalNamespace/MultiplayerDuelScoreManager.hpp"
#include "GlobalNamespace/MultiplayerLocalActiveClient.hpp"
#include "GlobalNamespace/MultiplayerScoreItem.hpp"
#include "GlobalNamespace/MultiplayerScoreProvider.hpp"
#include "GlobalNamespace/MultiplayerScoreRingItem.hpp"
#include "GlobalNamespace/MultiplayerScoreRingManager.hpp"
#include "GlobalNamespace/PartyFreePlayFlowCoordinator.hpp"
#include "GlobalNamespace/RankModel.hpp"
#include "GlobalNamespace/ResultsTableCell.hpp"
#include "GlobalNamespace/ResultsTableView.hpp"
#include "GlobalNamespace/BeatmapCallbacksController.hpp"
#include "GlobalNamespace/NoteData.hpp"
#include "GlobalNamespace/SliderData.hpp"
#include "GlobalNamespace/BeatmapData.hpp"
#include "GlobalNamespace/BeatmapDataSortedListForTypeAndIds_1.hpp"

#include "System/DateTime.hpp"

#include "TMPro/TextMeshPro.hpp"
#include "TMPro/TextMeshProUGUI.hpp"

#include "UnityEngine/Resources.hpp"
#include "UnityEngine/SpriteRenderer.hpp"
#include "UnityEngine/Time.hpp"

#include "Utils/ScoreUtils.hpp"
#include "Utils/MapUtils.hpp"
#include "main.hpp"
#include <algorithm>
#include <string>
#include <type_traits>
#include <unordered_map>

using namespace GlobalNamespace;
using namespace ScorePercentage::Utils;
using namespace ScorePercentage::MapUtils;
using namespace UnityEngine;

bool isMapDataValid = false;
std::string nitoID = "QXzRo+cwkPArBeq+0i4yxw";
std::pair<int, int> myIndexScore = {0, 0};
SafePtrUnity<AudioTimeSyncController> localTimeController;
std::unordered_map<std::string, SafePtrUnity<MultiplayerConnectedPlayerSongTimeSyncController>> playerTimeControllers;
std::string lastDuelScoreText;
float nextPlayerControllerSearchTime = 0.0f;
float ringUpdateTimer = 0.0f;
float modifierMultiplier;
std::vector<std::pair<int, float>> scoreValues;

template<typename T>
requires (std::is_convertible_v<T, BeatmapDataItem*>)
ListW<T> GetBeatmapDataItems(IReadonlyBeatmapData* data) {
    auto* beatmapDataItems = System::Collections::Generic::List_1<T>::New_ctor(reinterpret_cast<BeatmapData*>(data)->GetBeatmapDataItems<T>(0));
    // auto* beatmapDataItems = List_1<T>::New_ctor(data->GetBeatmapDataItems<T>(0));
    return ListW<T>(beatmapDataItems);
};

void CreateScoreTimeValues(IReadonlyBeatmapData* data){
        ClearVector<std::pair<int, float>>(&scoreValues);
        for (auto& noteData : GetBeatmapDataItems<NoteData*>(data)){
            if (noteData->get_scoringType().value__ != -1 && noteData->get_scoringType().value__ != 0){
                scoreValues.push_back(std::make_pair(noteData->get_scoringType().value__ == 4 ? 85 : 115, noteData->get_time()));
            }
        }
        for (auto& sliderData : GetBeatmapDataItems<SliderData*>(data)){
            if (sliderData->get_sliderType().value__ == 1){
                for (int i = 1; i < sliderData->get_sliceCount(); i++){
                    scoreValues.push_back(std::make_pair(20, LerpU(sliderData->get_time(), sliderData->get_tailTime(), (float)i / (sliderData->get_sliceCount() - 1))));
                }
            }
        }
        if (scoreValues.empty()) return;
        std::sort(scoreValues.begin(), scoreValues.end(), [](auto &left, auto &right) { return left.second < right.second; });
        int count = 0, multiplier = 0, maxScore = 0;
        for (auto& p : scoreValues){
            count++;
            multiplier = count < 2 ? 1 : count < 6 ? 2 : count < 14 ? 4 : 8;
            maxScore += (int)(p.first * multiplier * modifierMultiplier);
            p.first = maxScore;
        }
        getLogger().info("Last Index: {}\nMax Score: {}", scoreValues.back().first, maxScore);
    }

int getMaxScoreAtTime(float songTime){
    if (scoreValues.empty()) return 0;
    auto it = std::lower_bound(scoreValues.begin(), scoreValues.end(), songTime,
        [](const std::pair<int, float>& entry, float time) { return entry.second < time; });
    if (it == scoreValues.begin()) return 0;
    --it;
    return it->first;
}

AudioTimeSyncController* getLocalTimeController(){
    if (localTimeController) return localTimeController.ptr();
    auto* controller = Resources::FindObjectsOfTypeAll<AudioTimeSyncController*>().front_or_default();
    if (controller) localTimeController = controller;
    return controller;
}

MultiplayerConnectedPlayerSongTimeSyncController* getPlayerTimeController(StringW userId){
    std::string key = userId;
    auto it = playerTimeControllers.find(key);
    if (it != playerTimeControllers.end()){
        if (it->second) return it->second.ptr();
        playerTimeControllers.erase(it);
    }
    float now = Time::get_unscaledTime();
    if (now < nextPlayerControllerSearchTime) return nullptr;
    nextPlayerControllerSearchTime = now + 1.0f;
    auto controllers = Resources::FindObjectsOfTypeAll<MultiplayerConnectedPlayerSongTimeSyncController*>();
    for (auto* controller : controllers){
        if (!controller) continue;
        auto* connectedPlayer = controller->_connectedPlayer;
        if (!connectedPlayer) continue;
        std::string connectedUserId = connectedPlayer->get_userId();
        if (connectedUserId == key){
            playerTimeControllers[key] = controller;
            return controller;
        }
    }
    return nullptr;
}

bool getSongTimeForPlayer(StringW userId, float& songTime){
    auto* playerController = getPlayerTimeController(userId);
    if (playerController){
        songTime = playerController->get_songTime();
        return true;
    }
    auto* localController = getLocalTimeController();
    if (localController){
        songTime = localController->get_songTime();
        return true;
    }
    return false;
}

void setScoreDiffPercentageFormat(MultiplayerScoreDiffText* self, bool enabled){
    if (!self->_onPlatformText) return;
    auto* text = self->_onPlatformText.unsafePtr();
    if (text->get_enableWordWrapping() == !enabled) return;
    text->set_richText(enabled);
    text->set_enableWordWrapping(!enabled);
    if (!self->_backgroundSpriteRenderer) return;
    auto* transform = (RectTransform*)self->_backgroundSpriteRenderer->get_transform().ptr();
    auto scale = transform->get_localScale();
    scale.x *= enabled ? 2.0f : 0.5f;
    transform->set_localScale(scale);
}

void toggleMultiResultsTableFormat(bool value, ResultsTableCell* cell){
    cell->_rankText->set_enableWordWrapping(!value);
    cell->_rankText->set_richText(value);
    cell->_scoreText->set_richText(value);
    cell->_scoreText->set_enableWordWrapping(!value);
    int multiplier = value ? 1 : -1;
    cell->_scoreText->get_transform()->set_localPosition(Vector3::op_Addition(cell->_scoreText->get_transform()->get_localPosition(), Vector3(multiplier * -5, 0, 0)));
    cell->_rankText->get_transform()->set_localPosition(Vector3::op_Addition(cell->_rankText->get_transform()->get_localPosition(), Vector3(multiplier * -2, 0, 0)));
}

MAKE_HOOK_MATCH(Results_SetData, &ResultsTableCell::SetData, void, ResultsTableCell* self, int order, IConnectedPlayer* connectedPlayer, LevelCompletionResults* levelCompletionResults){
    Results_SetData(self, order, connectedPlayer, levelCompletionResults);
    bool passedLevel = levelCompletionResults->levelEndStateType.value__ == 1 ? true : false;
    if (GET_VALUE(multiShowPercentageOnResults)){
        if (!self->_rankText->get_richText()) toggleMultiResultsTableFormat(true, self);
        bool isNoFail = levelCompletionResults->gameplayModifiers->get_noFailOn0Energy() && levelCompletionResults->energy == 0;
        int totalMisses = levelCompletionResults->missedCount + levelCompletionResults->badCutsCount;
        std::string percentageText = Round(CalculatePercentage(mapData.maxScore, levelCompletionResults->modifiedScore), 2);
        std::string score = self->_scoreText->get_text();
        std::string preText = !passedLevel ? "F" + tab : isNoFail ? "NF" + tab : "";
        std::string missText = levelCompletionResults->fullCombo ? "FC" : preText + "<color=red>X</color><size=65%> </size>" + std::to_string(totalMisses);
        self->_rankText->set_text(percentageText + "<size=75%>%</size>");
        self->_scoreText->set_text(missText + tab + score);
        getLogger().info("Index Max Score: {}", myIndexScore.second);
        getLogger().info("Index Score Percentage: {:.2f}", CalculatePercentage(myIndexScore.second, levelCompletionResults->modifiedScore));
        getLogger().info("True Final Score: {:.2f}", CalculatePercentage(mapData.maxScore, levelCompletionResults->modifiedScore));
    }
    else{
        if (self->_rankText->get_richText()) toggleMultiResultsTableFormat(false, self);
        if (!passedLevel) self->_rankText->set_text("F");
        else self->_rankText->set_text(RankModel::GetRankName(levelCompletionResults->rank));
    }
    // write new highscore to file
    // if (connectedPlayer->get_isMe() && (levelCompletionResults->modifiedScore - mapData.currentScore > 0) && passedLevel && bs_utils::Submission::getEnabled()){
    if (connectedPlayer->get_isMe() && (levelCompletionResults->modifiedScore - mapData.currentScore > 0) && passedLevel && !MetaCore::Game::IsScoreSubmissionDisabled()){
        int misses = levelCompletionResults->missedCount;
        int badCut = levelCompletionResults->badCutsCount;
        std::string currentTime = System::DateTime::get_UtcNow().ToLocalTime().ToString("D");
        ConfigHelper::UpdateBeatMapInfo(mapData.mapID, mapData.idString, misses, badCut, 0, currentTime);
    }
}

bool setScoreItemTextIfChanged(MultiplayerScoreItem* item, const std::string& scoreText){
    if (!item) return false;
    if (item->_scoreText && std::string(item->_scoreText->get_text()) == scoreText) return true;
    item->SetScore(scoreText);
    return true;
}

bool updateScoreRingForPlayer(MultiplayerScoreRingManager* self, IConnectedPlayer* playerToUpdate){
    if (!self || !playerToUpdate) return false;
    auto scoreRingItemW = self->GetScoreRingItem(playerToUpdate->get_userId());
    if (!scoreRingItemW) return false;
    auto* scoreRingItem = scoreRingItemW.unsafePtr();
    MultiplayerScoreProvider::RankedPlayer* player = nullptr;
    bool flag = self->_scoreProvider && self->_scoreProvider->TryGetScore(playerToUpdate->get_userId(), player);
    if (!flag || !player) return false;
    if (player->get_isFailed()){
        setScoreItemTextIfChanged(scoreRingItem, "X");
        return true;
    }
    float currentSongTime = 0.0f;
    if (!scoreValues.empty() && !getSongTimeForPlayer(playerToUpdate->get_userId(), currentSongTime)){
        return false;
    }
    int maxPossibleScore = getMaxScoreAtTime(currentSongTime);
    if (playerToUpdate->get_isMe()) myIndexScore.second = maxPossibleScore;
    int userScore = player->get_score();
    std::string userPercentage = Round(CalculatePercentage(maxPossibleScore, userScore), 2);
    std::string scoreText = std::to_string(userScore) + " (" + userPercentage + "%)";
    setScoreItemTextIfChanged(scoreRingItem, scoreText);
    return true;
}

MAKE_HOOK_MATCH(ScoreRingManager_UpdateScoreText, &MultiplayerScoreRingManager::UpdateScore, void, MultiplayerScoreRingManager* self, IConnectedPlayer* playerToUpdate){
    if (!GET_VALUE(multiLivePercentages)){
        ScoreRingManager_UpdateScoreText(self, playerToUpdate);
        return;
    }
    if (!updateScoreRingForPlayer(self, playerToUpdate)){
        ScoreRingManager_UpdateScoreText(self, playerToUpdate);
    }
}

MAKE_HOOK_MATCH(ScoreRingManager_Update, &MultiplayerScoreRingManager::Update, void, MultiplayerScoreRingManager* self){
    ScoreRingManager_Update(self);
    if (!GET_VALUE(multiLivePercentages) || !self || !self->_allActivePlayers) return;
    ringUpdateTimer += Time::get_unscaledDeltaTime();
    if (ringUpdateTimer < 0.1f) return;
    ringUpdateTimer = 0.0f;
    ListW<IConnectedPlayer*> players(self->_allActivePlayers);
    for (auto* player : players){
        updateScoreRingForPlayer(self, player);
    }
}

void updateDuelScoreItem(MultiplayerDuelScoreManager* self){
    if (!GET_VALUE(multiLivePercentages) || !self) return;
    auto* scoreItem = self->_scoreItem.unsafePtr();
    if (!scoreItem) return;
    auto* opponent = self->_opponentPlayer;
    if (!opponent || !self->_scoreProvider) return;
    StringW userId = opponent->get_userId();
    MultiplayerScoreProvider::RankedPlayer* player = nullptr;
    if (!self->_scoreProvider->TryGetScore(userId, player) || !player || player->get_isFailed()) return;
    float currentSongTime = 0.0f;
    if (!scoreValues.empty() && !getSongTimeForPlayer(userId, currentSongTime)) return;
    int maxPossibleScore = getMaxScoreAtTime(currentSongTime);
    int userScore = player->get_score();
    std::string userPercentage = Round(CalculatePercentage(maxPossibleScore, userScore), 2);
    std::string scoreText = std::to_string(userScore) + " (" + userPercentage + "%)";
    if (scoreText != lastDuelScoreText){
        lastDuelScoreText = scoreText;
        getLogger().info("Duel opponent score: {}", scoreText);
    }
    setScoreItemTextIfChanged(scoreItem, scoreText);
}

MAKE_HOOK_MATCH(DuelScoreManager_UpdateScoreAndName, &MultiplayerDuelScoreManager::UpdateScoreAndName, void, MultiplayerDuelScoreManager* self){
    DuelScoreManager_UpdateScoreAndName(self);
    updateDuelScoreItem(self);
}

MAKE_HOOK_MATCH(ScoreDiff_UpdateText, &MultiplayerScoreDiffText::AnimateScoreDiff, void, MultiplayerScoreDiffText* self, int scoreDiff){
    ScoreDiff_UpdateText(self, scoreDiff);
    if (!self || !self->_onPlatformText) return;
    bool showPercentage = GET_VALUE(multiPercentageDifference);
    AudioTimeSyncController* localController = showPercentage ? getLocalTimeController() : nullptr;
    if (localController){
        setScoreDiffPercentageFormat(self, true);
        float currentSongTime = localController->get_songTime();
        int maxPossibleScore = getMaxScoreAtTime(currentSongTime);
        myIndexScore.second = maxPossibleScore;
        std::string baseText = self->_onPlatformText->get_text();
        std::string posneg = (scoreDiff >= 0) ? "+" : "";
        std::string percentageText = " (" + posneg + Round(CalculatePercentage(maxPossibleScore, scoreDiff), 2) + "%)";
        self->_onPlatformText->set_text(baseText + percentageText);
    }
    else{
        setScoreDiffPercentageFormat(self, false);
    }
}

MAKE_HOOK_MATCH(Local_Start, &MultiplayerLocalActiveClient::Start, void, MultiplayerLocalActiveClient* self){
    Local_Start(self);
    localTimeController = self->_audioTimeSyncController;
    myIndexScore = {0, 0};
}

MAKE_HOOK_MATCH(ConnectedPlayer_Start, &MultiplayerConnectedPlayerSongTimeSyncController::StartSong, void, MultiplayerConnectedPlayerSongTimeSyncController* self, int64_t songStartSyncTime){
    ConnectedPlayer_Start(self, songStartSyncTime);
    auto* connectedPlayer = self->_connectedPlayer;
    if (!connectedPlayer) return;
    std::string userId = connectedPlayer->get_userId();
    playerTimeControllers[userId] = self;
}

MAKE_HOOK_MATCH(BeatmapData_Init, &BeatmapCallbacksController::_ctor, void, BeatmapCallbacksController* self, BeatmapCallbacksController::InitData* initData)
{
    BeatmapData_Init(self, initData);
    playerTimeControllers.clear();
    lastDuelScoreText.clear();
    nextPlayerControllerSearchTime = 0.0f;
    ringUpdateTimer = 0.0f;
    CreateScoreTimeValues(initData->beatmapData);
    if (!isMapDataValid) return;
    isMapDataValid = false;
    ScorePercentage::MapUtils::updateMaxScoreFromIReadonlyBeatmapData(initData->beatmapData);
}

void ScorePercentage::MultiplayerHooks::InstallHooks(){
    INSTALL_HOOK(getLogger(), Local_Start);
    INSTALL_HOOK(getLogger(), ConnectedPlayer_Start);
    INSTALL_HOOK(getLogger(), ScoreRingManager_UpdateScoreText);
    INSTALL_HOOK(getLogger(), ScoreRingManager_Update);
    INSTALL_HOOK(getLogger(), DuelScoreManager_UpdateScoreAndName);
    INSTALL_HOOK(getLogger(), ScoreDiff_UpdateText);
    INSTALL_HOOK(getLogger(), Results_SetData);
    INSTALL_HOOK(getLogger(), BeatmapData_Init);
}
