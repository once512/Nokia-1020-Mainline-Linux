#include "bt_game.h"

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace bt {

BounceGame *gGame = nullptr;
int16_t BounceGame::SIN_COS_TABLE[360] = {};

namespace {

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

constexpr int16_t kLevelResIDs[16] = {
    ResourceID::LEVELS_LEVEL_CAMPAIGN01_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN02_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN03_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN04_RLEF,
    ResourceID::LEVELS_LEVEL_EXTRA01_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN05_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN06_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN07_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN08_RLEF,
    ResourceID::LEVELS_LEVEL_EXTRA02_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN09_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN10_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN11_RLEF,
    ResourceID::LEVELS_LEVEL_CAMPAIGN12_RLEF,
    ResourceID::LEVELS_LEVEL_EXTRA03_RLEF,
    ResourceID::LEVELS_LEVEL_OBJ01_CANNON_RLEF
};

constexpr int16_t kLevelNameMsgIDs[15] = {
    MessageID::LEVEL_MISTY_MORNING,
    MessageID::LEVEL_UNFRIENDLY_FRIENDS,
    MessageID::LEVEL_SEEKING_ANSWERS,
    MessageID::LEVEL_BUMPY_CRACKS,
    MessageID::LEVEL_SECRET_STALKWAY,
    MessageID::LEVEL_INTO_THE_MINES,
    MessageID::LEVEL_A_GLOOMY_PATH,
    MessageID::LEVEL_RUMBLING_SOUNDS,
    MessageID::LEVEL_TRAPPED_IN_MACHINE,
    MessageID::LEVEL_TUNNEL_OF_TREASURES,
    MessageID::LEVEL_WICKED_CIRCUS,
    MessageID::LEVEL_HUNTING_COLOURS,
    MessageID::LEVEL_ALMOST_THERE,
    MessageID::LEVEL_FINAL_RIDE,
    MessageID::LEVEL_FANTASTIC_FAIR
};

constexpr int16_t kLevelCoverArtIDs[15] = {
    359, 363, 364, 365, 328,
    366, 367, 368, 369, 329,
    370, 360, 361, 362, 330
};

constexpr int16_t kLevelEggTrophyReqs[45] = {
    30, 29, 26,
    30, 28, 26,
    30, 25, 21,
    30, 25, 20,
    30, 30, 30,
    30, 28, 25,
    30, 28, 22,
    30, 27, 20,
    30, 27, 24,
    30, 30, 30,
    30, 29, 27,
    30, 28, 19,
    30, 25, 20,
    30, 25, 20,
    30, 30, 30
};

constexpr int16_t kLevelTimerTrophyReqs[45] = {
    30, 40, 50,
    36, 45, 55,
    35, 40, 48,
    32, 42, 50,
    9999, 9999, 9999,
    34, 45, 60,
    75, 85, 95,
    42, 46, 55,
    45, 55, 65,
    9999, 9999, 9999,
    45, 50, 58,
    60, 70, 80,
    48, 54, 60,
    24, 34, 44,
    9999, 9999, 9999
};

constexpr float kEggScoreMult[15] = {
    0.937f, 0.969f, 0.659f, 0.937f, 1.412f,
    0.969f, 2.121f, 1.298f, 1.298f, 1.011f,
    1.298f, 1.921f, 1.298f, 0.712f, 1.195f
};

constexpr int kBonusLevelInfo[6] = {
    LevelID::SECRET_STALKWAY, 60,
    LevelID::TUNNEL_OF_TREASURES, 200,
    LevelID::FANTASTIC_FAIR, 400
};

constexpr int kFormeUnlockLevels[2] = {3, 8};
constexpr int16_t kNumberFontIDs[10] = {90, 91, 92, 93, 94, 95, 96, 97, 98, 99};
constexpr int16_t kTrophyImageIDs[3] = {314, 315, 389};

// Exact parallax layer sprite tables (Act 1, Act 2, Act 3)
constexpr int16_t kAct1Near[1] = {388};
constexpr int16_t kAct1Mid[1]  = {251};
constexpr int16_t kAct1Far[1]  = {252};

constexpr int16_t kAct2Near[1] = {373};
constexpr int16_t kAct2Mid[1]  = {161};
constexpr int16_t kAct2Far[2]  = {159, 160};

constexpr int16_t kAct3Mid[1]  = {113};
constexpr int16_t kAct3Far[1]  = {114};
constexpr int16_t kAct3Sky[1]  = {353};

// Top-right HUD pills in menus (logical 533x320)
constexpr UiHitRect kLangPillRect  = {432.0f, 8.0f, 46.0f, 22.0f, -1, -1};
constexpr UiHitRect kAudioPillRect = {484.0f, 8.0f, 38.0f, 22.0f, -1, -1};
// In-game top-center Pause pill
constexpr UiHitRect kPausePillRect = {246.0f, 6.0f, 42.0f, 20.0f, -1, -1};

// Touch controls layout (logical 533x320 landscape)
// Left half: hidden floating joystick (shows only a minimal glowing dot under the finger!)
// Right half: tap anywhere to jump/fire; contextual Form-Switch button sits top-right below timer only when unlocked!
constexpr float kJoyBaseR      = 34.0f;
constexpr float kJoyKnobR      = 12.0f;
constexpr float kJoyFollowDist = 40.0f;
constexpr float kJoyDeadzone   = 6.0f;
constexpr float kBtnFormCX     = 502.0f;
constexpr float kBtnFormCY     = 54.0f;
constexpr float kBtnFormR      = 20.0f;

constexpr int kLayoutMainMenuTitlePad = 129;
constexpr int kLayoutDefTitlePadTop = 40;
constexpr int kLayoutDefTitlePadBot = 5;
constexpr int kLayoutDefVertMargin = 56;
constexpr int kLayoutDefHorizMargin = 20;

} // namespace

// ============================================================================
// Construction & Static Helpers
// ============================================================================

BounceGame::BounceGame() : rng(static_cast<uint64_t>(nowMs())) {
    generateSinCosTable();
    GameObject::dummyParent = &dummyParentObj;

    winParticle                 = std::make_unique<ParticleObject>(20,  0,    0, 0, 0, 35, 4, std::vector<int>{420, 426, 402, 408}, 1840, -4);
    waterSplashParticle         = std::make_unique<ParticleObject>(20,  0, -200, 0, 0,  0, 0, std::vector<int>{526, 516, 531, 521},  800,  7);
    bubbleParticle              = std::make_unique<ParticleObject>(150, 0,   80, 0, 0,  0, 1, std::vector<int>{536},                4000,  7);
    superBounceParticle         = std::make_unique<ParticleObject>(10,  0,    0, 0, 0,  0, 6, std::vector<int>{420, 426},           1000, -5);
    cannonParticle              = std::make_unique<ParticleObject>(10,  0,    0, 0, 0, 30, 2, std::vector<int>{390, 420},            800, -1);
    eggCollectParticle          = std::make_unique<ParticleObject>(50,  0,    0, 0, 0, 85, 3, std::vector<int>{420, 426},            540, -2);
    enemyDeathParticle          = std::make_unique<ParticleObject>(50,  0,    0, 0, 0, 35, 4, std::vector<int>{414, 396, 420},      1840, -3);
    colorMachineDestroyParticle = std::make_unique<ParticleObject>(24,  0,    0, 0, 0, 35, 4, std::vector<int>{390, 414, 396},      2040, -6);
    airTunnelParticle           = std::make_unique<ParticleObject>(150, 0,    0, 0, 0,  0, 7, std::vector<int>{437, 432},           2000, 15);
}

BounceGame::~BounceGame() {
    audio.stop();
    if (gGame == this) gGame = nullptr;
}

void BounceGame::generateSinCosTable() {
    int curve = 0;
    int tangent = 57 * 360;
    for (int angle = 0; angle < 360; ++angle) {
        int s = curve / 57;
        SIN_COS_TABLE[angle] = static_cast<int16_t>(s);
        tangent -= s;
        curve += tangent / 57;
    }
}

int BounceGame::getLevelType(int levelId) {
    int result = 2;
    if (levelId <= LevelID::TUNNEL_OF_TREASURES) result = 1;
    if (levelId <= LevelID::SECRET_STALKWAY) return 0;
    return result;
}

bool BounceGame::isBonusLevel(int levelId) {
    for (int i = 0; i < 6; i += 2) {
        if (levelId == kBonusLevelInfo[i]) return true;
    }
    return false;
}

void BounceGame::setPlayerState(int state) {
    EventObject::eventVars[0] = state;
}

int BounceGame::getPlayerState() {
    return EventObject::eventVars[0];
}

QString BounceGame::getLevelChapterNumber(int levelId) {
    int countBonus = 0;
    for (int i = 0; i < 6 && levelId >= kBonusLevelInfo[i]; i += 2) {
        countBonus++;
    }
    return isBonusLevel(levelId)
        ? QString::number(countBonus)
        : QString::number((levelId + 1) - countBonus);
}

QString BounceGame::formatGameTimer(int seconds) {
    int mm = seconds / 60;
    int ss = seconds % 60;
    return (ss < 10) ? QString("%1:0%2").arg(mm).arg(ss) : QString("%1:%2").arg(mm).arg(ss);
}

int BounceGame::getLevelMusicID() const {
    switch (currentLevel) {
        case LevelID::SECRET_STALKWAY:
        case LevelID::TUNNEL_OF_TREASURES:
        case LevelID::FANTASTIC_FAIR:
            return ResourceID::AUDIO_BGM_LEVEL_BONUS_MID;
        case LevelID::BUMPY_CRACKS:
        case LevelID::TRAPPED_IN_MACHINE:
        case LevelID::FINAL_RIDE:
            return ResourceID::AUDIO_BGM_LEVEL_BOSS_MID;
        default:
            break;
    }
    switch (getLevelType(currentLevel)) {
        case 0: return ResourceID::AUDIO_BGM_LEVEL_ACT01_MID;
        case 1: return ResourceID::AUDIO_BGM_LEVEL_ACT02_MID;
        default: return ResourceID::AUDIO_BGM_LEVEL_ACT03_MID;
    }
}

// ============================================================================
// Initialization & Smoke Test
// ============================================================================

bool BounceGame::init(const std::string &packDir, bool useChinese, int startLevel, bool unlockAll) {
    gGame = this;
    res.setUseChinese(useChinese);
    if (!res.init(packDir)) {
        return false;
    }

    // Save path under ~/.config/lumia-bouncetales/save.bin
    const char *home = std::getenv("HOME");
    std::string cfgDir = std::string(home && home[0] ? home : "/root") + "/.config/lumia-bouncetales";
    QDir().mkpath(QString::fromStdString(cfgDir));
    m_savePath = cfgDir + "/save.bin";

    // Preload base UI & audio resources (exact match to SYSTEM_EVENT_START)
    res.loadBatch(ResourceID::GRAPHICS_UIARROWS_RES);
    res.loadBatch(ResourceID::GRAPHICS_UILEVELSTATS_RES);
    res.loadBatch(ResourceID::GRAPHICS_UINUMBERFONT_RES);
    res.loadBatch(ResourceID::GRAPHICS_UIMAINMENU_RES);
    res.loadBatch(ResourceID::GRAPHICS_UILEVELSELECT_RES);
    res.loadBatch(ResourceID::GRAPHICS_SPLASHLOGO_RES);
    res.loadBatch(ResourceID::LAYOUT_MENULAYOUTA_RES);
    res.loadBatch(ResourceID::LAYOUT_INFOLAYOUT_RES);
    res.loadResidentSet(0);

    loadSaveFile();
    if (unlockAll) {
        for (int i = 0; i < LevelID::LEVEL_IDX_MAX; ++i) {
            debugLevelUnlock(i);
        }
    }

    audio.start(res.audioDir());

    GameObject::setScreenSpaceMatrixByWindow(currentWidth, currentHeight);
    BounceObject::updateScreenSpaceConstants();

    if (startLevel >= 0 && startLevel < LevelID::LEVEL_IDX_MAX) {
        for (int i = 0; i <= startLevel; ++i) debugLevelUnlock(i);
        m_selectedLevelId = startLevel;
        currentLevel = startLevel;
        loadLevelResources(currentLevel);
        m_isLevelActive = true;
        levelPaused = false;
        loadLevel();
        m_gameMainState = 4;
        setIngameHID();
        audio.playMusic(getLevelMusicID(), -1);
    } else {
        // Brief Rovio/Nokia splash logo (900ms), then classic Title Storybook Cover!
        m_gameMainState = 2;
        m_splashStartMs = nowMs();
        m_drawUI = nullptr;
    }
    return true;
}

bool BounceGame::smokeTestAllLevels() {
    gGame = this;
    GameObject::setScreenSpaceMatrixByWindow(currentWidth, currentHeight);
    BounceObject::updateScreenSpaceConstants();
    for (int lvl = 0; lvl < LevelID::LEVEL_IDX_MAX; ++lvl) {
        currentLevel = lvl;
        loadLevelResources(lvl);
        loadLevel();
        if (!rootLevelObj || !bounceObj) {
            std::fprintf(stderr, "[BT] SMOKE FAIL level %d: root=%p bounce=%p\n",
                         lvl, (void*)rootLevelObj, (void*)bounceObj);
            return false;
        }
        // Run 5 physics & event steps to validate zero crashes
        updateDelta = 8;
        updatesPerDraw = 2;
        for (int s = 0; s < 5; ++s) {
            updateEvents();
        }
        std::fprintf(stderr, "[BT] Level %02d (%s): %zu objs, %zu events, %d eggs, player=(%.1f, %.1f), minY=%.1f OK\n",
                     lvl,
                     res.getMessage(kLevelNameMsgIDs[lvl]).toUtf8().constData(),
                     ownedLevelObjects.size(),
                     events.size(),
                     m_bonusLevelEggLimit,
                     LP32::toFloat(bounceObj->localObjectMatrix.translationX),
                     LP32::toFloat(bounceObj->localObjectMatrix.translationY),
                     LP32::toFloat(rootLevelObj->allBBoxMinY));
        unloadLevel();
    }
    return true;
}

// ============================================================================
// Save Persistence & Progression Helpers
// ============================================================================

void BounceGame::clearSaveData() {
    std::memset(m_levelSaveData, 0, sizeof(m_levelSaveData));
}

void BounceGame::loadSaveFile() {
    clearSaveData();
    std::ifstream f(m_savePath, std::ios::binary);
    uint8_t buf[122];
    if (f && f.read(reinterpret_cast<char*>(buf), 122) && buf[0] == 1 && buf[1] == 2) {
        for (int i = 0; i < 60; ++i) {
            m_levelSaveData[i] = readI16(buf, 2 + i * 2);
        }
        if (!wasLevelBeaten(LevelID::GAME_CLEAR_LEVEL)) {
            for (int lvl = LevelID::LEVEL_IDX_MAX - 1; lvl >= 0; --lvl) {
                if (!isBonusLevel(lvl) && isLevelUnlocked(lvl)) {
                    m_selectedLevelId = lvl;
                    break;
                }
            }
        }
    } else {
        unlockLevel(0);
        m_selectedLevelId = 0;
    }
}

void BounceGame::saveSaveFile() const {
    uint8_t buf[122];
    buf[0] = 1;
    buf[1] = 2;
    for (int i = 0; i < 60; ++i) {
        writeI16(buf, 2 + i * 2, m_levelSaveData[i]);
    }
    std::ofstream f(m_savePath, std::ios::binary | std::ios::trunc);
    if (f) f.write(reinterpret_cast<const char*>(buf), 122);
}

bool BounceGame::wasLevelBeaten(int levelId) const {
    if (levelId < 0 || levelId >= LevelID::LEVEL_IDX_MAX) return false;
    int t = getLevelClearTime(levelId);
    return t > 0 && t < 9999;
}

bool BounceGame::isLevelUnlocked(int levelId) const {
    if (levelId < 0 || levelId >= LevelID::LEVEL_IDX_MAX) return false;
    return getLevelClearTime(levelId) > 0;
}

void BounceGame::unlockLevel(int levelId) {
    if (levelId < 0 || levelId >= LevelID::LEVEL_IDX_MAX) return;
    if (getLevelClearTime(levelId) == 0) {
        m_levelSaveData[(levelId << 2) + 1] = 9999;
    }
}

void BounceGame::debugLevelUnlock(int levelId) {
    if (levelId < 0 || levelId >= LevelID::LEVEL_IDX_MAX) return;
    int s = getLevelClearTime(levelId);
    if (s == 0 || s == 9999) {
        m_levelSaveData[(levelId << 2) + 1] = 300;
    }
}

void BounceGame::updateLevelStats(int levelId, int16_t eggs, int16_t clearSec, int16_t score) {
    int off = levelId << 2;
    if (eggs > m_levelSaveData[off]) m_levelSaveData[off] = eggs;
    if (clearSec < m_levelSaveData[off + 1] || m_levelSaveData[off + 1] == 0) m_levelSaveData[off + 1] = clearSec;
    if (score > m_levelSaveData[off + 2]) m_levelSaveData[off + 2] = score;
    if (score > m_levelSaveData[off + 3]) m_levelSaveData[off + 3] = score;
}

int BounceGame::getTotalEggCount() const {
    int sum = 0;
    for (int i = 0; i < LevelID::LEVEL_IDX_MAX; ++i) sum += getLevelEggCount(i);
    return sum;
}

int BounceGame::getLevelEggCount(int levelId) const { return m_levelSaveData[levelId << 2]; }
int BounceGame::getLevelClearTime(int levelId) const { return m_levelSaveData[(levelId << 2) + 1]; }
int16_t BounceGame::getLevelLocalHighScore(int levelId) const { return m_levelSaveData[(levelId << 2) + 2]; }
int16_t BounceGame::getLevelGlobalHighScore(int levelId) const { return m_levelSaveData[(levelId << 2) + 3]; }

int BounceGame::getCollectionChallengeRank(int levelId) const {
    int eggs = getLevelEggCount(levelId);
    if (eggs >= kLevelEggTrophyReqs[levelId * 3]) return 2;
    if (eggs >= kLevelEggTrophyReqs[levelId * 3 + 1]) return 1;
    if (eggs >= kLevelEggTrophyReqs[levelId * 3 + 2]) return 0;
    return -1;
}

int BounceGame::getTimerChallengeRank(int levelId) const {
    int t = getLevelClearTime(levelId);
    if (t <= 0) return -1;
    if (t <= kLevelTimerTrophyReqs[levelId * 3]) return 2;
    if (t <= kLevelTimerTrophyReqs[levelId * 3 + 1]) return 1;
    if (t <= kLevelTimerTrophyReqs[levelId * 3 + 2]) return 0;
    return -1;
}

bool BounceGame::checkSuperBounceUnlocked() const {
    for (int i = 0; i < LevelID::LEVEL_IDX_MAX; ++i) {
        if (getLevelEggCount(i) < kLevelEggTrophyReqs[i * 3] ||
            getLevelClearTime(i) > kLevelTimerTrophyReqs[i * 3] ||
            getLevelClearTime(i) <= 0) {
            return false;
        }
    }
    return true;
}

int BounceGame::getUnlockedFormeCount() const {
    int c = 0;
    if (wasLevelBeaten(kFormeUnlockLevels[0]) ||
        (currentLevel == kFormeUnlockLevels[0] && EventObject::eventVars[2] > 0)) {
        c = 1;
    }
    if (wasLevelBeaten(kFormeUnlockLevels[1]) ||
        (currentLevel == kFormeUnlockLevels[1] && EventObject::eventVars[2] > 0)) {
        return 2;
    }
    return c;
}

// ============================================================================
// Stolen Colors (GPU + Vector exact formula)
// ============================================================================

bool BounceGame::isEffectiveStolenColor() const {
    return (m_isColorsAreStolen && !m_isFlashToOtherColorMode) ||
           (!m_isColorsAreStolen && m_isFlashToOtherColorMode);
}

uint32_t BounceGame::getStolenColorIfApplicable(uint32_t argb) const {
    if (!isEffectiveStolenColor()) return argb;
    uint32_t a = argb & 0xFF000000u;
    uint32_t r = (argb >> 16) & 0xFFu;
    uint32_t g = (argb >> 8) & 0xFFu;
    uint32_t b = argb & 0xFFu;
    return a | (((g + b) >> 1) << 16) | (((b + r) >> 1) << 8) | ((r + g) >> 1);
}

// ============================================================================
// Field Messages
// ============================================================================

void BounceGame::pushFieldMessage(int msgId) {
    if (m_fieldMessagePointer < 5) {
        m_fieldMessageQueue[m_fieldMessagePointer++] = msgId;
    }
}

void BounceGame::popFieldMessage() {
    if (!m_isFieldMessageShowing && m_fieldMessagePointer > 0) {
        setUI(GameScene::INFO_FIELD_MESSAGE);
        m_isBlockingEvent = true;
        m_isFieldMessageShowing = true;
        for (int i = 0; i < 4; ++i) {
            m_fieldMessageQueue[i] = m_fieldMessageQueue[i + 1];
        }
        m_fieldMessagePointer--;
    }
}

// ============================================================================
// Softkeys
// ============================================================================

void BounceGame::setSoftkey(int idx, const QString &text, int type, bool active) {
    if (idx < 0 || idx >= 3) return;
    m_softkeyTexts[idx] = text;
    m_softkeyTypes[idx] = type;
    m_softkeyActive[idx] = active;
}

void BounceGame::resetSoftkeys() {
    for (int i = 0; i < 3; ++i) {
        m_softkeyTexts[i].clear();
        m_softkeyTypes[i] = -1;
        m_softkeyActive[i] = false;
    }
}

int BounceGame::getSoftkeyBarHeight() const {
    return renderer.getFontHeight(-3) + 6;
}

void BounceGame::setIngameHID() {
    m_drawUI = nullptr;
    resetSoftkeys();
    setSoftkey(UILayout::SOFTKEY_RIGHT, QString(), 1, true);
    m_keyDownMask = 0;
    m_keyHitMask = 0;
    m_buttonsHeld = 0;
    m_keyQueue.clear();
    m_joyActive = false;
    m_joyFingerId = -1;
    m_jumpRippleTimer = 0;
    m_prevTouchJumpDown = false;
}

void BounceGame::updateLevelStartSoftkeyByUnlock(UILayout &layout) {
    if (isLevelUnlocked(m_selectedLevelId)) {
        layout.changeSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_SELECT), 0, true);
    } else {
        layout.changeSoftkey(UILayout::SOFTKEY_CENTER, QString(), 0, false);
    }
}

void BounceGame::cycleLevelSelectLeft(UILayout &layout, bool updateSoftkeys) {
    if (m_selectedLevelId != 0) {
        bool fast = m_lastSelectedLevelId > m_selectedLevelId;
        m_lastSelectedLevelId = m_selectedLevelId;
        m_selectedLevelId--;
        if (m_bookAnimTime == 650 || fast) m_bookAnimTime = 0;
        m_targetBookAnimTime = 650;
        if (updateSoftkeys) updateLevelStartSoftkeyByUnlock(layout);
        audio.playSfx(SfxType::MenuClick);
    }
}

void BounceGame::cycleLevelSelectRight(UILayout &layout, bool updateSoftkeys) {
    if (m_selectedLevelId != LevelID::LEVEL_IDX_MAX - 1) {
        bool fast = m_lastSelectedLevelId < m_selectedLevelId;
        m_lastSelectedLevelId = m_selectedLevelId;
        m_selectedLevelId++;
        if (m_bookAnimTime == 0 || fast) m_bookAnimTime = 650;
        m_targetBookAnimTime = 0;
        if (updateSoftkeys) updateLevelStartSoftkeyByUnlock(layout);
        audio.playSfx(SfxType::MenuClick);
    }
}

// ============================================================================
// Level Loading & Unloading (exact 1:1 RLEF binary parser)
// ============================================================================

void BounceGame::loadLevelResources(int levelId) {
    res.loadBatch(kLevelResIDs[levelId]);
    res.loadBatch(kLevelResIDs[CANNON_LEVEL_INDEX]);
    res.loadBatch(ResourceID::GRAPHICS_BALLHIGHLIGHT_RES);
    res.loadBatch(ResourceID::GRAPHICS_BALLPARTS_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJDOOR_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJLEVER_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJSIGNBOARD_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJFRIEND_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJSTONEWALL_RES);
    res.loadBatch(ResourceID::GRAPHICS_UIPAUSEMENU_RES);
    res.loadBatch(ResourceID::GRAPHICS_ENEMY00CANDLE_RES);
    res.loadBatch(ResourceID::GRAPHICS_ENEMY02MOLE_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJHYPNOTOID_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJSPIKE_RES);
    res.loadBatch(ResourceID::GRAPHICS_PARTICLESPLASH_RES);
    res.loadBatch(ResourceID::GRAPHICS_PARTICLECOMMON_RES);
    res.loadBatch(ResourceID::GRAPHICS_BALLBUMPYCRACKS_RES);
    res.loadBatch(ResourceID::GRAPHICS_OBJEGG_RES);
    switch (getLevelType(levelId)) {
        case 0:
            res.loadBatch(ResourceID::GRAPHICS_LEVELACT01_RES);
            res.loadBatch(ResourceID::GRAPHICS_OBJCOLORMACHINE_RES);
            res.loadBatch(ResourceID::GRAPHICS_OBJCOLORMACHINEBROKEN_RES);
            break;
        case 1:
            res.loadBatch(ResourceID::GRAPHICS_LEVELACT02_RES);
            res.loadBatch(ResourceID::GRAPHICS_OBJCOLORMACHINE_RES);
            res.loadBatch(ResourceID::GRAPHICS_OBJCOLORMACHINEBROKEN_RES);
            break;
        default:
            res.loadBatch(ResourceID::GRAPHICS_LEVELACT03_RES);
            res.loadBatch(ResourceID::GRAPHICS_OBJCANNON_RES);
            res.loadBatch(ResourceID::GRAPHICS_OBJCOLORMACHINE_RES);
            break;
    }
}

void BounceGame::unloadLevel() {
    rootLevelObj = nullptr;
    GameObject::cameraTarget = nullptr;
    bounceObj = nullptr;
    currentCannon = nullptr;
    events.clear();
    EventObject::currentEventsPtr = nullptr;
    enemyDeadEgg.reset();
    ownedLevelObjects.clear();
    cannonModels.clear();
    m_isColorsAreStolen = false;
    m_isFlashToOtherColorMode = false;
    m_stolenColorsAnimCountdown = 0;
    m_stolenColorsFlashCountdown = 0;
    res.unloadBatch(kLevelResIDs[currentLevel]);
    res.unloadBatch(kLevelResIDs[CANNON_LEVEL_INDEX]);
}

void BounceGame::loadLevel() {
    unloadLevel();
    loadLevelResources(currentLevel);
    updatesPerDraw = 2;

    for (int i = 0; i < 5; ++i) m_fieldMessageQueue[i] = -1;
    m_fieldMessagePointer = 0;
    m_isFieldMessageShowing = false;
    m_reqReloadFieldMsg = false;
    m_hasFieldMessageParam = false;
    m_reqQuitLevelAfterFieldMessage = false;

    isSuperBounceUnlocked = checkSuperBounceUnlocked();
    GameObject::cameraBounceFactor = 90;
    GameObject::cameraStabilizeSpeed = 140;
    levelTimer = 0;
    m_totalGameTime = 0;
    eggCount = 0;
    m_calcScore = 0;
    waterSingletonFlag = false;
    m_isBlockingEvent = false;
    GameObject::setScreenSpaceMatrixByWindow(currentWidth, currentHeight);
    BounceObject::updateScreenSpaceConstants();

    // 1. Parse cannon geometry models (bu)
    const auto *cannonData = res.getLoadedResData(kLevelResIDs[CANNON_LEVEL_INDEX]);
    if (cannonData && cannonData->size() > 14) {
        const uint8_t *cb = cannonData->data();
        int16_t cnt = readI16(cb, 8);
        cannonModels.resize(cnt);
        int pos = 14;
        int16_t cmnId = 0;
        while (pos < static_cast<int>(cannonData->size())) {
            uint8_t key = cb[pos++];
            if (key == LevelKey::END) break;
            int16_t dataSize = readI16(cb, pos);
            pos += 2;
            if (key == LevelKey::GEOMETRY && cmnId < cnt) {
                auto geom = std::make_unique<GeometryObject>();
                geom->setObjectId(cmnId);
                geom->readData(cb, pos);
                cannonModels[cmnId++] = std::move(geom);
            }
            pos += dataSize;
        }
    }

    // 2. Parse actual chapter RLEF file (bf..bt)
    const auto *lvlData = res.getLoadedResData(kLevelResIDs[currentLevel]);
    if (!lvlData || lvlData->size() < 15) return;
    const uint8_t *lb = lvlData->data();

    int16_t objCount = readI16(lb, 8);
    ownedLevelObjects.resize(objCount);
    std::vector<GameObject*> rawPtrs(objCount, nullptr);
    events.clear();

    int curPos = 15;
    uint8_t key = lb[14];
    int16_t objID = 0;
    m_bonusLevelEggLimit = 0;

    while (key != LevelKey::END && objID < objCount && curPos + 2 <= static_cast<int>(lvlData->size())) {
        int16_t dataLen = readI16(lb, curPos);
        int afterPos = curPos + 2;
        std::unique_ptr<GameObject> created;

        switch (key) {
            case LevelKey::GEOMETRY: {
                auto g = std::make_unique<GeometryObject>();
                g->setObjectId(objID);
                g->readData(lb, afterPos);
                created = std::move(g);
                break;
            }
            case LevelKey::EVENT: {
                auto ev = std::make_unique<EventObject>();
                ev->setObjectId(objID);
                ev->readData(lb, afterPos);
                events.push_back(ev.get());
                created = std::move(ev);
                break;
            }
            case LevelKey::PLAYER: {
                auto p = std::make_unique<BounceObject>(true);
                bounceObj = p.get();
                p->setObjectId(objID);
                p->readData(lb, afterPos);
                p->initialize();
                checkpointPosX = p->localObjectMatrix.translationX;
                checkpointPosY = p->localObjectMatrix.translationY;
                created = std::move(p);
                break;
            }
            case LevelKey::SPRITE: {
                auto sp = std::make_unique<SpriteObject>();
                sp->setObjectId(objID);
                sp->readData(lb, afterPos);
                sp->initialize();
                created = std::move(sp);
                break;
            }
            case LevelKey::WATER: {
                auto w = std::make_unique<WaterObject>();
                w->setObjectId(objID);
                w->readData(lb, afterPos);
                w->initialize();
                created = std::move(w);
                break;
            }
            case LevelKey::CANNON: {
                auto c = std::make_unique<CannonObject>();
                c->setObjectId(objID);
                c->readData(lb, afterPos);
                c->initialize();
                created = std::move(c);
                break;
            }
            case LevelKey::TRAMPOLINE: {
                auto tr = std::make_unique<TrampolineObject>();
                tr->setObjectId(objID);
                tr->readData(lb, afterPos);
                tr->initialize();
                created = std::move(tr);
                break;
            }
            case LevelKey::EGG: {
                auto eg = std::make_unique<EggObject>();
                eg->setObjectId(objID);
                eg->readData(lb, afterPos);
                eg->initialize();
                m_bonusLevelEggLimit++;
                created = std::move(eg);
                break;
            }
            case LevelKey::FRIEND: {
                auto fr = std::make_unique<BounceObject>(false);
                fr->setObjectId(objID);
                fr->readData(lb, afterPos);
                fr->initialize();
                created = std::move(fr);
                break;
            }
            case LevelKey::ENEMY: {
                auto en = std::make_unique<EnemyObject>();
                en->setObjectId(objID);
                en->readData(lb, afterPos);
                en->initialize();
                m_bonusLevelEggLimit++;
                created = std::move(en);
                break;
            }
            default: {
                auto g = std::make_unique<GameObject>();
                g->setObjectId(objID);
                g->readData(lb, afterPos);
                created = std::move(g);
                break;
            }
        }

        rawPtrs[objID] = created.get();
        ownedLevelObjects[objID] = std::move(created);
        objID++;

        int nextKeyIdx = afterPos + dataLen;
        if (nextKeyIdx >= static_cast<int>(lvlData->size())) break;
        key = lb[nextKeyIdx];
        curPos = nextKeyIdx + 1;
    }

    GameObject::makeObjectLinks(rawPtrs);
    for (auto *obj : rawPtrs) {
        if (obj && obj->getObjType() == BounceObject::TYPEID) {
            obj->makeIndependent();
        }
    }

    rootLevelObj = rawPtrs.empty() ? nullptr : rawPtrs[0];
    if (!rootLevelObj) return;

    // Reset dummyParent children before attaching new particles
    dummyParentObj.firstChildNode = nullptr;

    enemyDeadEgg = std::make_unique<EggObject>();
    enemyDeadEgg->setObjectId(objID++);
    enemyDeadEgg->setParent(rootLevelObj);
    enemyDeadEgg->localObjectMatrix.m00 = LP32::ONE;
    enemyDeadEgg->localObjectMatrix.m01 = 0;
    enemyDeadEgg->localObjectMatrix.translationX = LP32::fromInt(30000);
    enemyDeadEgg->localObjectMatrix.m10 = 0;
    enemyDeadEgg->localObjectMatrix.m11 = LP32::ONE;
    enemyDeadEgg->localObjectMatrix.translationY = LP32::fromInt(30000);
    enemyDeadEgg->renderCalcMatrix.setFromMatrix(enemyDeadEgg->localObjectMatrix);
    enemyDeadEgg->initialize();

    auto attachParticle = [&](std::unique_ptr<ParticleObject> &p) {
        p->parentNode = nullptr;
        p->previousNode = nullptr;
        p->nextNode = nullptr;
        p->firstChildNode = nullptr;
        p->particleCount = -1;
        p->setObjectId(objID++);
        p->attachToObject(rootLevelObj);
    };
    attachParticle(bubbleParticle);
    attachParticle(waterSplashParticle);
    attachParticle(cannonParticle);
    attachParticle(eggCollectParticle);
    attachParticle(enemyDeathParticle);
    attachParticle(winParticle);
    attachParticle(superBounceParticle);
    attachParticle(colorMachineDestroyParticle);
    attachParticle(airTunnelParticle);

    GameObject::allocateRenderPool(objID + 16);

    std::memset(EventObject::eventVars, 0, sizeof(EventObject::eventVars));
    EventObject::currentEventsPtr = &events;
    setPlayerState(PLAYER_STATE_PLAY);
    EventObject::eventVars[1] = 0;
    EventObject::eventVars[2] = 0;
    EventObject::eventVars[7] = 0;

    GameObject::cameraTarget = bounceObj;
    GameObject::snapCameraToTarget();
    m_parallaxBaseCamY = GameObject::cameraMatrix.translationY;

    m_isColorsAreStolen = false;
    m_isFlashToOtherColorMode = false;
    m_stolenColorsAnimCountdown = 0;
    m_stolenColorsFlashCountdown = 0;

    if (bounceObj) {
        bounceObj->fadeColor = 0xFF000000u;
        bounceObj->eyeFrame = 0;
        bounceObj->idleAnimStartTimer = 3000;
    }

    bool noBonusBeaten = true;
    for (int i = 0; i < 6; i += 2) {
        if (wasLevelBeaten(kBonusLevelInfo[i])) noBonusBeaten = false;
    }
    if (noBonusBeaten && isBonusLevel(currentLevel)) {
        pushFieldMessage(MessageID::GUIDE_TEXT_3);
    }

    // Populate initial AABBs cleanly
    rootLevelObj->updateBBox();
}

void BounceGame::levelEnded() {
    m_isLevelActive = false;
    m_exitLevelReturnScene = GameScene::INFO_CHAPTER_COMPLETE;
    setPlayerState(PLAYER_STATE_PLAY);
    audio.stopMusic();
    unloadLevel();
    m_gameMainState = 3;
    setUI(m_exitLevelReturnScene);
    audio.playMusic(ResourceID::AUDIO_BGM_TITLE_MID, -1);
}

// ============================================================================
// UI Scene Setup (exact 1:1 with BounceGame.java setUI)
// ============================================================================

void BounceGame::setUI(int uiID) {
    if (m_gameMainState == 2) m_gameMainState = 3;
    m_ui.clear();
    m_ui.disableSoftkey(0);
    m_ui.disableSoftkey(1);
    m_ui.disableSoftkey(2);
    m_ui.resetAttributes();
    m_ui.uiID = uiID;
    m_ui.setElemDefaultAttribute(UIElement::FONT, -2);
    m_ui.setAttribute(UILayout::FONT, -2);

    int ingamePopupW = std::min(currentWidth - 40 + 4, 340);

    switch (uiID) {
        case GameScene::MENU_HIGH_SCORES: {
            m_ui.loadFromResource(ResourceID::LAYOUT_INFOLAYOUT_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -3);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setAttribute(UILayout::MARGIN_LEFT, 2);
            m_ui.setAttribute(UILayout::MARGIN_RIGHT, 2);
            m_ui.setAttribute(UILayout::TITLE_PADDING_TOP, 4);
            m_ui.setAttribute(UILayout::TITLE_PADDING_BOTTOM, kLayoutDefTitlePadBot);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, (240 - (kLayoutDefHorizMargin << 1)) + 4);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, 320 - kLayoutDefVertMargin - 36);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setElemDefaultAttribute(UIElement::FLAG_3, 0);
            m_ui.setElemDefaultAttribute(UIElement::ICON_ALIGNMENT, 32);
            m_ui.setAttribute(UILayout::BLOCK_INCREMENT, renderer.getFontHeight(-3) << 1);
            m_ui.setTitle(res.getMessage(MessageID::UI_HIGH_SCORES), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_BACK), 0, GameScene::MENU_TITLE, true);

            bool any = false;
            for (int i = 0; i < LevelID::LEVEL_IDX_MAX; ++i) {
                if (getLevelGlobalHighScore(i) > 0) any = true;
            }
            if (any) {
                for (int i = 0; i < LevelID::LEVEL_IDX_MAX; ++i) {
                    int hs = std::max(0, int(getLevelGlobalHighScore(i)));
                    QString ch = isBonusLevel(i)
                        ? res.getMessage(MessageID::UI_CHAPTERNO_BONUS, getLevelChapterNumber(i))
                        : res.getMessage(MessageID::UI_CHAPTERNO_STD, getLevelChapterNumber(i));
                    m_ui.addElement(std::make_unique<UIElement>(ch + "\n" + QString::number(hs), i == 0 ? -1 : 89, &m_ui, -1));
                }
            } else {
                m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::EMPTY), -1, &m_ui, -1));
            }
            break;
        }
        case GameScene::MENU_TITLE: {
            m_ui.loadFromResource(ResourceID::LAYOUT_MENULAYOUTA_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -2);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setElemDefaultAttribute(UIElement::AUTO_WIDTH, UIElement::AUTO_WIDTH_BIT);
            m_ui.setAttribute(UILayout::TITLE_PADDING_TOP, kLayoutMainMenuTitlePad);
            m_ui.setAttribute(UILayout::SCROLL_WRAPAROUND, UILayout::SCROLL_WRAPAROUND_BIT);
            m_ui.setAttribute(UILayout::MARGIN_TOP, 14);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, 240);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, 320);
            m_ui.setElemDefaultAttribute(UIElement::FONT_TEXT_COLOR_SELECTED, 0xFF7800);
            m_ui.setTitle(QString(), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_SELECT), 0, -2, true);
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_LEAVE), 0, GameScene::QUIT_GAME, false);
            if (isLevelUnlocked(1)) {
                m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_CONTINUE), -1, &m_ui, GameScene::MENU_LEVEL_SELECT));
                m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_NEW_GAME), -1, &m_ui, GameScene::MENU_NEW_GAME));
            } else {
                m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_NEW_GAME), -1, &m_ui, GameScene::MENU_LEVEL_SELECT));
                m_selectedLevelId = 0;
            }
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_HIGH_SCORES), -1, &m_ui, GameScene::MENU_HIGH_SCORES));
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_GUIDE), -1, &m_ui, GameScene::MENU_GUIDE));
            m_ui.setSelectedOption(m_lastMenuOption);
            break;
        }
        case GameScene::MENU_LEVEL_SELECT: {
            m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_SELECT), 0, GameScene::ENTER_LEVEL, true);
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_BACK), 0, GameScene::MENU_TITLE, true);
            updateLevelStartSoftkeyByUnlock(m_ui);
            break;
        }
        case GameScene::MENU_NEW_GAME: {
            m_ui.loadFromResource(ResourceID::LAYOUT_MENULAYOUTA_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -3);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, (240 - (kLayoutDefHorizMargin << 1)) + 4);
            m_ui.setAttribute(UILayout::TITLE_PADDING_TOP, 0);
            m_ui.setAttribute(UILayout::TITLE_PADDING_BOTTOM, kLayoutDefTitlePadBot);
            m_ui.setAttribute(UILayout::MARGIN_BOTTOM, 180);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setAttribute(UILayout::PACKED_HEIGHT, UILayout::PACKED_HEIGHT_BIT);
            m_ui.setTitle(res.getMessage(MessageID::DIALOG_NEW_GAME), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_YES), 0, GameScene::START_NEW_GAME, false);
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_NO), 0, GameScene::MENU_TITLE, true);
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::GAME_PROGRESS_WILL_BE_LOST), -1, &m_ui, -1));
            break;
        }
        case GameScene::MENU_GUIDE: {
            m_ui.loadFromResource(ResourceID::LAYOUT_INFOLAYOUT_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -3);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setAttribute(UILayout::MARGIN_LEFT, 2);
            m_ui.setAttribute(UILayout::MARGIN_RIGHT, 2);
            m_ui.setAttribute(UILayout::TITLE_PADDING_TOP, 4);
            m_ui.setAttribute(UILayout::TITLE_PADDING_BOTTOM, kLayoutDefTitlePadBot);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, (240 - (kLayoutDefHorizMargin << 1)) + 4);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, 320 - kLayoutDefVertMargin - 36);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setElemDefaultAttribute(UIElement::FLAG_3, 0);
            m_ui.setElemDefaultAttribute(UIElement::ICON_ALIGNMENT, 32);
            m_ui.setAttribute(UILayout::BLOCK_INCREMENT, renderer.getFontHeight(-3) << 1);
            m_ui.setTitle(res.getMessage(MessageID::UI_GUIDE), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_BACK), 0, GameScene::MENU_TITLE, true);
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::GUIDE_TEXT_1), -1, &m_ui, -1));
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::GUIDE_TEXT_2), 102, &m_ui, -1));
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::GUIDE_TEXT_3), -1, &m_ui, -1));
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::GUIDE_TEXT_4), 371, &m_ui, -1));
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::GUIDE_TEXT_5), 372, &m_ui, -1));
            break;
        }
        case GameScene::CONFIRM_QUIT_GAME: {
            m_ui.setTitle(res.getMessage(MessageID::DIALOG_QUIT_GAME), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_YES), 0, GameScene::QUIT_GAME, false);
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_NO), 0, GameScene::MENU_TITLE, true);
            break;
        }
        case GameScene::MENU_PAUSE: {
            m_ui.loadFromResource(ResourceID::LAYOUT_MENULAYOUTA_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -3);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setElemDefaultAttribute(UIElement::AUTO_WIDTH, UIElement::AUTO_WIDTH_BIT);
            m_ui.setAttribute(UILayout::MARGIN_LEFT, 8);
            m_ui.setAttribute(UILayout::MARGIN_RIGHT, 8);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, ingamePopupW);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, 240);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setAttribute(UILayout::PACKED_HEIGHT, UILayout::PACKED_HEIGHT_BIT);
            m_ui.setAttribute(UILayout::SCROLL_WRAPAROUND, UILayout::SCROLL_WRAPAROUND_BIT);
            m_ui.setElemDefaultAttribute(UIElement::FONT_TEXT_COLOR_SELECTED, 0xFF7800);
            m_ui.setAttribute(UILayout::SOFTKEY_BAR, 0);
            m_ui.setTitle(res.getMessage(MessageID::DIALOG_PAUSE_MENU), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_SELECT), 0, -2, true);
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_QUIT), 0, GameScene::CONFIRM_EXIT_LEVEL, true);
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_CONTINUE_LEVEL), -1, &m_ui, GameScene::UNPAUSE_LEVEL));
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_RESTART_LEVEL), -1, &m_ui, GameScene::CONFIRM_RESTART_LEVEL));
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::UI_RETURN_LEVEL_SELECT), -1, &m_ui, GameScene::CONFIRM_RETURN_LEVEL_SELECT));
            m_ui.setSelectedOption(m_lastMenuOption);
            break;
        }
        case GameScene::CONFIRM_RESTART_LEVEL:
        case GameScene::CONFIRM_RETURN_LEVEL_SELECT:
        case GameScene::CONFIRM_EXIT_LEVEL: {
            m_ui.loadFromResource(ResourceID::LAYOUT_MENULAYOUTA_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -3);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setElemDefaultAttribute(UIElement::AUTO_WIDTH, UIElement::AUTO_WIDTH_BIT);
            m_ui.setAttribute(UILayout::MARGIN_LEFT, 8);
            m_ui.setAttribute(UILayout::MARGIN_RIGHT, 8);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, ingamePopupW);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, currentHeight - 40);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setAttribute(UILayout::PACKED_HEIGHT, UILayout::PACKED_HEIGHT_BIT);
            m_ui.setAttribute(UILayout::SOFTKEY_BAR, 0);
            if (uiID == GameScene::CONFIRM_RESTART_LEVEL) {
                m_ui.setTitle(res.getMessage(MessageID::DIALOG_RESTART_LEVEL), -1, 1);
                m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_YES), 0, GameScene::RESTART_LEVEL, false);
            } else if (uiID == GameScene::CONFIRM_RETURN_LEVEL_SELECT) {
                m_exitLevelReturnScene = GameScene::MENU_LEVEL_SELECT;
                m_ui.setTitle(res.getMessage(MessageID::DIALOG_RETURN_LEVEL_SELECT), -1, 1);
                m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_YES), 0, GameScene::EXIT_LEVEL, false);
            } else {
                m_exitLevelReturnScene = GameScene::MENU_TITLE;
                m_ui.setTitle(res.getMessage(MessageID::DIALOG_QUIT_GAME), -1, 1);
                m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_YES), 0, GameScene::EXIT_LEVEL, false);
            }
            m_ui.setSoftkey(UILayout::SOFTKEY_RIGHT, res.getMessage(MessageID::UI_NO), 0, GameScene::MENU_PAUSE, true);
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::LEVEL_PROGRESS_WILL_BE_LOST), -1, &m_ui, -1));
            break;
        }
        case GameScene::INFO_CHAPTER_COMPLETE: {
            m_ui.loadFromResource(ResourceID::LAYOUT_INFOLAYOUT_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -3);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setAttribute(UILayout::TITLE_PADDING_TOP, 4);
            m_ui.setAttribute(UILayout::TITLE_PADDING_BOTTOM, kLayoutDefTitlePadBot);
            m_ui.setAttribute(UILayout::MARGIN_LEFT, 2);
            m_ui.setAttribute(UILayout::MARGIN_RIGHT, 2);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, (240 - (kLayoutDefHorizMargin << 1)) + 4);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, 320 - kLayoutDefVertMargin - 36);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setTitle(res.getMessage(MessageID::CHAPTER_COMPLETE), -1, 1);
            if (m_wasSuperBounceJustUnlocked) {
                m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_OK), 0, GameScene::INFO_GAME_COMPLETED, true);
            } else if (m_wasFinalLevelJustBeaten) {
                m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_OK), 0, GameScene::INFO_GAME_BEATEN, true);
            } else {
                m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_OK), 0, GameScene::MENU_LEVEL_SELECT, true);
            }
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(MessageID::SCORE, m_calcScore), -1, &m_ui, -1));
            m_ui.addElement(std::make_unique<UIElement>(QString("%1/%2").arg(eggCount).arg(m_bonusLevelEggLimit), 102, &m_ui, -1));
            m_ui.addElement(std::make_unique<UIElement>(formatGameTimer(levelTimer / 1000), 103, &m_ui, -1));
            if (m_highScoreBeaten) {
                auto hsEl = std::make_unique<UIElement>(res.getMessage(MessageID::NEW_HIGH_SCORE), -1, &m_ui, -1);
                hsEl->setAttribute(UIElement::TEXT_ALIGNMENT, 8);
                hsEl->setText(res.getMessage(MessageID::NEW_HIGH_SCORE), -1);
                m_ui.addElement(std::move(hsEl));
            }
            if (wasLevelBeaten(LevelID::GAME_CLEAR_LEVEL) && !m_wasFinalLevelJustBeaten && !isBonusLevel(currentLevel)) {
                bool anyMedals = false;
                if (m_timerChallengeTrophy >= 0) {
                    int16_t tid = kTrophyImageIDs[m_timerChallengeTrophy];
                    anyMedals = true;
                    auto el = std::make_unique<UIElement>(res.getMessage(MessageID::TIMER_CHALLENGE), tid, &m_ui, -1);
                    el->setAttribute(UIElement::ICON_ALIGNMENT, 16);
                    el->setAttribute(UIElement::FLAG_3, 64);
                    el->setAttribute(UIElement::TEXT_ALIGNMENT, 8);
                    el->setText(res.getMessage(MessageID::TIMER_CHALLENGE), tid);
                    m_ui.addElement(std::move(el));
                }
                if (m_collectionChallengeTrophy >= 0) {
                    int16_t tid = kTrophyImageIDs[m_collectionChallengeTrophy];
                    anyMedals = true;
                    auto el = std::make_unique<UIElement>(res.getMessage(MessageID::COLLECTION_CHALLENGE), tid, &m_ui, -1);
                    el->setAttribute(UIElement::ICON_ALIGNMENT, 16);
                    el->setAttribute(UIElement::FLAG_3, 64);
                    el->setAttribute(UIElement::TEXT_ALIGNMENT, 8);
                    el->setText(res.getMessage(MessageID::COLLECTION_CHALLENGE), tid);
                    m_ui.addElement(std::move(el));
                }
                if (!anyMedals) {
                    auto el = std::make_unique<UIElement>(res.getMessage(MessageID::NO_MEDALS_WON), -1, &m_ui, -1);
                    el->setAttribute(UIElement::TEXT_ALIGNMENT, 8);
                    el->setText(res.getMessage(MessageID::NO_MEDALS_WON), -1);
                    m_ui.addElement(std::move(el));
                }
            }
            m_wasFinalLevelJustBeaten = false;
            m_wasSuperBounceJustUnlocked = false;
            m_timerChallengeTrophy = -1;
            m_collectionChallengeTrophy = -1;
            m_highScoreBeaten = false;
            cycleLevelSelectRight(m_ui, false);
            break;
        }
        case GameScene::INFO_GAME_BEATEN:
        case GameScene::INFO_GAME_COMPLETED: {
            m_ui.loadFromResource(ResourceID::LAYOUT_INFOLAYOUT_RES);
            m_ui.setElemDefaultAttribute(UIElement::FONT, -3);
            m_ui.setAttribute(UILayout::FONT, -2);
            m_ui.setAttribute(UILayout::TITLE_PADDING_TOP, 4);
            m_ui.setAttribute(UILayout::TITLE_PADDING_BOTTOM, kLayoutDefTitlePadBot);
            m_ui.setAttribute(UILayout::MARGIN_LEFT, 2);
            m_ui.setAttribute(UILayout::MARGIN_RIGHT, 2);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, (240 - (kLayoutDefHorizMargin << 1)) + 4);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, 320 - kLayoutDefVertMargin - 36);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            bool comp = (uiID == GameScene::INFO_GAME_COMPLETED);
            m_ui.setTitle(res.getMessage(comp ? MessageID::DIALOG_GAME_COMPLETED : MessageID::DIALOG_GAME_BEATEN), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_OK), 0, GameScene::MENU_LEVEL_SELECT, true);
            m_ui.addElement(std::make_unique<UIElement>(res.getMessage(comp ? MessageID::ALL_LEVELS_COMPLETED : MessageID::ALL_LEVELS_BEATEN), -1, &m_ui, -1));
            break;
        }
        case GameScene::INFO_FIELD_MESSAGE: {
            m_ui.setElemDefaultAttribute(UIElement::FONT, -1);
            m_ui.setAttribute(UILayout::FONT, -1);
            m_ui.setAttribute(UILayout::MARGIN_LEFT, 10);
            m_ui.setAttribute(UILayout::MARGIN_RIGHT, 10);
            m_ui.setAttribute(UILayout::MARGIN_TOP, 8);
            m_ui.setAttribute(UILayout::MARGIN_BOTTOM, 8);
            m_ui.setAttribute(UILayout::FIXED_WIDTH, ingamePopupW);
            m_ui.setAttribute(UILayout::FIXED_HEIGHT, currentHeight - 40);
            m_ui.setAttribute(UILayout::ANCHOR_CENTER, UILayout::ANCHOR_CENTER_BIT);
            m_ui.setAttribute(UILayout::PACKED_HEIGHT, UILayout::PACKED_HEIGHT_BIT);
            m_ui.setAttribute(UILayout::SOFTKEY_BAR, 0);
            m_ui.setTitle(QString(), -1, 1);
            m_ui.setSoftkey(UILayout::SOFTKEY_CENTER, res.getMessage(MessageID::UI_OK), 0, GameScene::CLOSE_FIELD_MESSAGE, true);
            if (m_reqReloadFieldMsg) {
                m_ui.addElement(std::make_unique<UIElement>(m_lastFieldMsg, -1, &m_ui, -1));
                m_reqReloadFieldMsg = false;
            } else {
                QString msg = m_hasFieldMessageParam
                    ? res.getMessage(m_fieldMessageQueue[0], m_fieldMessageParam)
                    : res.getMessage(m_fieldMessageQueue[0]);
                m_hasFieldMessageParam = false;
                if (msg.endsWith("\n\n")) msg.chop(2);
                else if (msg.startsWith("\n\n")) msg.remove(0, 2);
                m_lastFieldMsg = msg;
                m_ui.addElement(std::make_unique<UIElement>(msg, -1, &m_ui, -1));
            }
            break;
        }
        default:
            break;
    }

    m_drawUI = &m_ui;
    m_ui.setupSoftkeys();
    m_keyDownMask = 0;
    m_keyHitMask = 0;
    m_buttonsHeld = 0;
    m_keyQueue.clear();
    m_joyActive = false;
    m_joyFingerId = -1;
    m_jumpRippleTimer = 0;
    m_prevTouchJumpDown = false;
}

void BounceGame::changeScene(int sceneId) {
    if (sceneId != GameScene::MENU_TITLE && sceneId != GameScene::MENU_PAUSE) {
        m_lastMenuOption = 0;
    }
    switch (sceneId) {
        case GameScene::EXIT_LEVEL:
            audio.stopMusic();
            unloadLevel();
            m_isLevelActive = false;
            m_gameMainState = 3;
            setUI(m_exitLevelReturnScene);
            audio.playMusic(ResourceID::AUDIO_BGM_TITLE_MID, -1);
            break;
        case GameScene::LOAD_LEVEL:
        case 15:
            audio.stopMusic();
            loadLevelResources(currentLevel);
            if (!m_isLevelActive) {
                m_isLevelActive = true;
                levelPaused = false;
                loadLevel();
            }
            m_gameMainState = 4;
            setIngameHID();
            if (!levelPaused) audio.playMusic(getLevelMusicID(), -1);
            break;
        case GameScene::START_NEW_GAME:
            for (int i = 0; i < 60; ++i) {
                if ((i + 1) % 4 != 0) m_levelSaveData[i] = 0;
            }
            unlockLevel(0);
            m_selectedLevelId = 0;
            saveSaveFile();
            m_isLevelActive = false;
            setUI(GameScene::MENU_LEVEL_SELECT);
            break;
        case GameScene::MENU_GUIDE:
        case GameScene::MENU_HIGH_SCORES:
        case GameScene::MENU_NEW_GAME:
        case GameScene::CONFIRM_RESTART_LEVEL:
        case GameScene::CONFIRM_RETURN_LEVEL_SELECT:
        case GameScene::CONFIRM_EXIT_LEVEL:
            m_lastMenuOption = m_ui.getSelectedOption();
            setUI(sceneId);
            break;
        case GameScene::MENU_TITLE:
        case GameScene::MENU_LEVEL_SELECT:
        case GameScene::CONFIRM_QUIT_GAME:
        case GameScene::MENU_PAUSE:
        case GameScene::INFO_CHAPTER_COMPLETE:
        case GameScene::INFO_GAME_BEATEN:
        case GameScene::INFO_GAME_COMPLETED:
            setUI(sceneId);
            break;
        case GameScene::QUIT_GAME:
            reqQuit = true;
            break;
        case GameScene::CLOSE_FIELD_MESSAGE:
            m_isFieldMessageShowing = false;
            setIngameHID();
            if (m_reqQuitLevelAfterFieldMessage) {
                m_reqQuitLevelAfterFieldMessage = false;
                levelEnded();
            }
            break;
        case GameScene::RESTART_LEVEL:
            m_isColorsAreStolen = false;
            m_isFlashToOtherColorMode = false;
            [[fallthrough]];
        case GameScene::ENTER_LEVEL:
            if (isLevelUnlocked(m_selectedLevelId)) {
                m_bookAnimTime = m_targetBookAnimTime;
                m_isLevelActive = false;
                currentLevel = m_selectedLevelId;
                changeScene(GameScene::LOAD_LEVEL);
            }
            break;
        case GameScene::UNPAUSE_LEVEL:
            levelPaused = false;
            setIngameHID();
            audio.playMusic(getLevelMusicID(), -1);
            break;
        default:
            break;
    }
}

// ============================================================================
// Core Fixed-Timestep Simulation
// ============================================================================

bool BounceGame::checkButton(int keyCode) const {
    return (m_buttonsHeld & (1u << keyCode)) != 0;
}

void BounceGame::tickFrame(int elapsedMs) {
    if (reqQuit) return;
    elapsedMs = std::clamp(elapsedMs, 0, 66);
    if (m_jumpRippleTimer > 0) {
        m_jumpRippleTimer = std::max(0, m_jumpRippleTimer - elapsedMs);
    }

    if (m_gameMainState == 2) {
        if (nowMs() - m_splashStartMs > 850) {
            m_gameMainState = 3;
            audio.playMusic(ResourceID::AUDIO_BGM_TITLE_MID, -1);
            setUI(GameScene::MENU_TITLE);
        }
        return;
    }

    m_msAccum += elapsedMs;
    int stepMs = std::min(m_msAccum, 66);
    int perSub = stepMs / std::max(1, updatesPerDraw);
    if (perSub <= 0) {
        // Still drain immediate menu clicks/keys even if dt was tiny
        if (!m_keyQueue.empty()) {
            for (int k : m_keyQueue) handleKeyPressInternal(k);
            m_keyQueue.clear();
        }
        return;
    }
    m_msAccum -= perSub * updatesPerDraw;
    updateDelta = perSub;

    for (int sub = 0; sub < updatesPerDraw; ++sub) {
        for (int k : m_keyQueue) {
            handleKeyPressInternal(k);
        }
        m_keyQueue.clear();
        m_buttonsHeld = m_keyDownMask | m_keyHitMask | m_touchDownMask;
        m_keyHitMask = 0;
        stepUpdate();
        if (reqQuit) return;
    }
}

void BounceGame::updateEvents() {
    if (!rootLevelObj) return;
    if (m_isBlockingEvent) {
        EventObject::updateEvents(events);
        m_isBlockingEvent = false;
        return;
    }
    rootLevelObj->updateBBox();
    for (GameObject *obj = rootLevelObj; obj != nullptr; obj = obj->getNextNodeDescendToChildren(rootLevelObj)) {
        obj->updatePhysics();
    }
    if (bounceObj) {
        EventObject::checkBounceEventTrigger(events, bounceObj);
    }
    int stolenBefore = EventObject::eventVars[7];
    EventObject::updateEvents(events);
    if (EventObject::eventVars[7] != stolenBefore) {
        m_isFlashToOtherColorMode = false;
        m_stolenColorsAnimCountdown = 2000;
        m_stolenColorsFlashCountdown = 0;
    }
    for (GameObject *col = rootLevelObj; col != nullptr; col = col->getNextNodeDescendToChildren(rootLevelObj)) {
        col->checkCollisions(rootLevelObj);
    }
    if (reqCameraSnap) {
        GameObject::cameraVelocityX = 0;
        GameObject::cameraVelocityY = 0;
        GameObject::updateCamera(true);
        reqCameraSnap = false;
    } else {
        GameObject::updateCamera(false);
    }
}

void BounceGame::stepUpdate() {
    if (m_drawUI != nullptr) {
        m_drawUI->setupSoftkeys();
        m_drawUI->updateTitleScroll();
        return;
    }
    if (m_gameMainState != 4) return;

    if (levelPaused) {
        setUI(GameScene::MENU_PAUSE);
        audio.stopMusic();
        return;
    }
    if (m_reqReloadFieldMsg) {
        setUI(GameScene::INFO_FIELD_MESSAGE);
        m_isBlockingEvent = true;
        m_isFieldMessageShowing = true;
        return;
    }

    m_totalGameTime += updateDelta;
    waterSingletonFlag = false;

    switch (getPlayerState()) {
        case PLAYER_STATE_PLAY: {
            if (!bounceObj) break;
            bounceObj->zCoord = 0;
            if (EventObject::eventVars[1] != CONTROLLER_FROZEN) {
                levelTimer += updateDelta;
            }
            bool moving = false;
            if (EventObject::eventVars[1] == CONTROLLER_NORMAL) {
                if (checkButton(KeyCode::LEFT)) {
                    bounceObj->moveLeft();
                    moving = true;
                }
                if (checkButton(KeyCode::RIGHT)) {
                    bounceObj->moveRight();
                    moving = true;
                }
                if (checkButton(KeyCode::NUM5) || checkButton(KeyCode::NUM2) ||
                    checkButton(KeyCode::UP) || checkButton(KeyCode::SOFTKEY_MIDDLE)) {
                    bounceObj->jump(false);
                    moving = true;
                }
                if (moving) {
                    if (bounceObj->eyeFrame != 1) bounceObj->eyeFrame = 0;
                    bounceObj->idleAnimStartTimer = 3000;
                }
            } else if (EventObject::eventVars[1] == CONTROLLER_CANNON && currentCannon) {
                if (checkButton(KeyCode::UP)) currentCannon->rotateUp();
                if (checkButton(KeyCode::DOWN)) currentCannon->rotateDown();
                if (checkButton(KeyCode::NUM5) || checkButton(KeyCode::SOFTKEY_MIDDLE)) currentCannon->fire();
            }

            int prevVelVar = EventObject::eventVars[4];
            updateEvents();
            if (EventObject::eventVars[4] == 0 && prevVelVar != 0) {
                bounceObj->resetPhysics();
            }
            if (rootLevelObj && rootLevelObj->allBBoxMinY > -1500000000 &&
                int64_t(bounceObj->localObjectMatrix.translationY) < int64_t(rootLevelObj->allBBoxMinY) - int64_t(LP32::fromInt(300)) &&
                getPlayerState() == PLAYER_STATE_PLAY) {
                setPlayerState(PLAYER_STATE_LOSE);
            }
            if (eggCount == m_bonusLevelEggLimit && m_bonusLevelEggLimit > 0 && isBonusLevel(currentLevel)) {
                setPlayerState(PLAYER_STATE_WIN);
            }

            EventObject::eventVars[3] = bounceObj->ballForme;
            EventObject::eventVars[4] = static_cast<int32_t>(bounceObj->curVelocity);
            EventObject::eventVars[5] = static_cast<int32_t>(bounceObj->curXVelocity);
            EventObject::eventVars[6] = static_cast<int32_t>(bounceObj->curYVelocity);

            if (m_stolenColorsAnimCountdown > 0) {
                m_stolenColorsAnimCountdown -= updateDelta;
                m_stolenColorsFlashCountdown -= updateDelta;
                if (m_stolenColorsFlashCountdown <= 0) {
                    m_stolenColorsFlashCountdown = std::abs((rng.nextInt() % 200) + 300);
                    m_isFlashToOtherColorMode = true;
                }
                if (m_stolenColorsAnimCountdown <= 0) {
                    m_stolenColorsAnimCountdown = 0;
                    m_stolenColorsFlashCountdown = 0;
                    m_isFlashToOtherColorMode = false;
                    m_isColorsAreStolen = !m_isColorsAreStolen;
                }
            }
            break;
        }
        case PLAYER_STATE_LOSE:
            audio.playMusic(ResourceID::AUDIO_ME_LOSE_MID, 1);
            setPlayerState(PLAYER_STATE_LOSE_UPDATE);
            exitWaitTimer = 3000;
            deathBaseY = bounceObj ? bounceObj->localObjectMatrix.translationY : 0;
            break;
        case PLAYER_STATE_WIN:
            audio.playMusic(ResourceID::AUDIO_ME_WIN_MID, 1);
            setPlayerState(PLAYER_STATE_WIN_UPDATE);
            exitWaitTimer = 3000;
            if (bounceObj) {
                bounceObj->resetPhysics();
                if (isBonusLevel(currentLevel)) bounceObj->enablePhysics = false;
                winParticle->emitCircle(20, bounceObj->localObjectMatrix.translationX,
                                        bounceObj->localObjectMatrix.translationY, 740, 0, 1840, 230);
            }
            break;
        case PLAYER_STATE_LOSE_UPDATE:
            exitWaitTimer -= updateDelta;
            if (bounceObj) bounceObj->updateDeathAnimation();
            if (exitWaitTimer <= 0 && bounceObj) {
                bounceObj->setPosXY(checkpointPosX, checkpointPosY);
                reqCameraSnap = true;
                setPlayerState(PLAYER_STATE_PLAY);
                bounceObj->fadeColor = 0xFF000000u;
                audio.playMusic(getLevelMusicID(), -1);
            }
            break;
        case PLAYER_STATE_WIN_UPDATE:
            exitWaitTimer -= updateDelta;
            if (bounceObj) bounceObj->jump(true);
            updateEvents();
            if (exitWaitTimer <= 0) {
                int prevTimerRank = getTimerChallengeRank(currentLevel);
                int prevCollRank = getCollectionChallengeRank(currentLevel);
                int16_t prevHS = getLevelGlobalHighScore(currentLevel);
                bool prevFinal = wasLevelBeaten(LevelID::GAME_CLEAR_LEVEL);
                bool prevSuper = checkSuperBounceUnlocked();

                int16_t sec = static_cast<int16_t>(std::max(1, levelTimer / 1000));
                int score = static_cast<int>((float(eggCount * 10000) * kEggScoreMult[currentLevel]) / float(sec));
                score = std::clamp(score, 0, 32767);
                m_calcScore = score;
                updateLevelStats(currentLevel, static_cast<int16_t>(eggCount), sec, static_cast<int16_t>(score));

                if (!isBonusLevel(currentLevel)) {
                    int nxt = currentLevel + 1;
                    if (isBonusLevel(nxt)) nxt++;
                    if (nxt <= LevelID::FANTASTIC_FAIR && !isLevelUnlocked(nxt)) {
                        unlockLevel(nxt);
                    }
                }
                int bonusNo = 0;
                for (int i = 0; i < 6; i += 2) {
                    if (getTotalEggCount() >= kBonusLevelInfo[i + 1]) {
                        int bLvl = kBonusLevelInfo[i];
                        if (!isLevelUnlocked(bLvl)) {
                            unlockLevel(bLvl);
                            bonusNo = (i >> 1) + 1;
                        }
                    }
                }
                if (!prevFinal && wasLevelBeaten(LevelID::GAME_CLEAR_LEVEL)) m_wasFinalLevelJustBeaten = true;
                if (!prevSuper && checkSuperBounceUnlocked()) m_wasSuperBounceJustUnlocked = true;
                int newTR = getTimerChallengeRank(currentLevel);
                if (newTR > prevTimerRank) m_timerChallengeTrophy = newTR;
                int newCR = getCollectionChallengeRank(currentLevel);
                if (newCR > prevCollRank) m_collectionChallengeTrophy = newCR;
                if (getLevelGlobalHighScore(currentLevel) > prevHS) m_highScoreBeaten = true;
                saveSaveFile();

                if (bonusNo > 0) {
                    m_reqQuitLevelAfterFieldMessage = true;
                    m_fieldMessageParam = QString::number(bonusNo);
                    m_hasFieldMessageParam = true;
                    pushFieldMessage(MessageID::BONUS_CHAPTER_UNLOCKED);
                } else {
                    levelEnded();
                }
            }
            break;
        default:
            break;
    }

    popFieldMessage();
}

// ============================================================================
// Input Handling (Keyboard + Multi-Touch + Direct Menu Taps/Swipes)
// ============================================================================

void BounceGame::onKeyPress(int keyCode) {
    if (keyCode < 0 || keyCode >= 31) return;
    if (m_keyQueue.size() < 24) m_keyQueue.push_back(keyCode);
    m_keyDownMask |= (1u << keyCode);
    m_keyHitMask |= (1u << keyCode);
}

void BounceGame::onKeyRelease(int keyCode) {
    if (keyCode < 0 || keyCode >= 31) return;
    m_keyDownMask &= ~(1u << keyCode);
}

void BounceGame::handleKeyPressInternal(int keyCode) {
    if (m_drawUI != nullptr) {
        if (m_drawUI->uiID == GameScene::MENU_LEVEL_SELECT) {
            if (keyCode == KeyCode::NUM0) {
                if (++m_cheatIdx >= 3) {
                    for (int i = 0; i < LevelID::LEVEL_IDX_MAX; ++i) debugLevelUnlock(i);
                    m_cheatIdx = 0;
                    updateLevelStartSoftkeyByUnlock(*m_drawUI);
                    saveSaveFile();
                }
            } else {
                m_cheatIdx = 0;
            }
            if (keyCode == KeyCode::LEFT) {
                cycleLevelSelectLeft(*m_drawUI, true);
            } else if (keyCode == KeyCode::RIGHT) {
                cycleLevelSelectRight(*m_drawUI, true);
            }
        }
        m_drawUI->handleKeyCode(keyCode);
    } else if (m_gameMainState == 2) {
        m_gameMainState = 3;
        audio.playMusic(ResourceID::AUDIO_BGM_TITLE_MID, -1);
        setUI(GameScene::MENU_TITLE);
    } else if (m_gameMainState == 4) {
        if (keyCode == KeyCode::SOFTKEY_RIGHT) {
            levelPaused = true;
        } else if (keyCode == KeyCode::STAR) {
            if (bounceObj && EventObject::eventVars[1] == CONTROLLER_NORMAL &&
                getPlayerState() != PLAYER_STATE_LOSE_UPDATE) {
                bounceObj->cycleForme();
            }
        }
    }
}

void BounceGame::onTouchUpdate(const std::vector<TouchFinger> &fingers) {
    m_activeFingers = fingers;
    if (m_gameMainState != 4 || m_drawUI != nullptr) {
        m_touchDownMask = 0;
        m_prevTouchFormDown = false;
        m_prevTouchPauseDown = false;
        m_prevTouchJumpDown = false;
        m_joyActive = false;
        m_joyFingerId = -1;
        return;
    }

    uint32_t mask = 0;
    bool formDown = false;
    bool pauseDown = false;
    bool jumpDown = false;
    float jumpTapX = 0.0f, jumpTapY = 0.0f;
    bool inCannon = (EventObject::eventVars[1] == CONTROLLER_CANNON);
    bool formAvailable = (!inCannon && getUnlockedFormeCount() > 0);

    // Check whether the existing floating joystick finger is still down
    bool joyStillDown = false;
    if (m_joyActive) {
        for (const auto &f : fingers) {
            if (f.id == m_joyFingerId) {
                joyStillDown = true;
                break;
            }
        }
        if (!joyStillDown) {
            m_joyActive = false;
            m_joyFingerId = -1;
        }
    }

    for (const auto &f : fingers) {
        // 1. Top-center Pause pill (generous touch padding)
        if (f.lx >= kPausePillRect.x - 10.0f && f.lx <= kPausePillRect.x + kPausePillRect.w + 10.0f &&
            f.ly >= 0.0f && f.ly <= kPausePillRect.y + kPausePillRect.h + 10.0f) {
            pauseDown = true;
            continue;
        }

        // 2. Existing floating joystick finger (always tracks smoothly even if dragged past center)
        if (m_joyActive && f.id == m_joyFingerId) {
            m_joyCurX = f.lx;
            m_joyCurY = f.ly;
            float dx = m_joyCurX - m_joyOriginX;
            float dy = m_joyCurY - m_joyOriginY;
            float dist = std::hypot(dx, dy);
            if (dist > kJoyFollowDist) {
                float pull = (dist - kJoyFollowDist) / dist;
                m_joyOriginX = std::clamp(m_joyOriginX + dx * pull, kJoyBaseR + 4.0f, float(currentWidth) * 0.48f);
                m_joyOriginY = std::clamp(m_joyOriginY + dy * pull, 44.0f, float(currentHeight) - kJoyBaseR - 4.0f);
                dx = m_joyCurX - m_joyOriginX;
                dy = m_joyCurY - m_joyOriginY;
            }
            if (inCannon) {
                if (dy < -kJoyDeadzone || dx < -(kJoyDeadzone + 3.0f)) mask |= (1u << KeyCode::UP);
                else if (dy > kJoyDeadzone || dx > (kJoyDeadzone + 3.0f)) mask |= (1u << KeyCode::DOWN);
            } else {
                if (dx < -kJoyDeadzone) mask |= (1u << KeyCode::LEFT);
                else if (dx > kJoyDeadzone) mask |= (1u << KeyCode::RIGHT);
            }
            continue;
        }

        // 3. Contextual Form Switch button (bottom-right, ONLY when unlocked!)
        if (formAvailable) {
            float dxF = f.lx - kBtnFormCX, dyF = f.ly - kBtnFormCY;
            if (dxF * dxF + dyF * dyF <= (kBtnFormR + 12.0f) * (kBtnFormR + 12.0f)) {
                formDown = true;
                continue;
            }
        }

        // 4. Left half of screen: spawn hidden floating dynamic joystick right under the user's thumb!
        if (f.lx < float(currentWidth) * 0.50f && !m_joyActive) {
            m_joyActive = true;
            m_joyFingerId = f.id;
            m_joyOriginX = std::clamp(f.lx, kJoyBaseR + 4.0f, float(currentWidth) * 0.46f);
            m_joyOriginY = std::clamp(f.ly, 44.0f, float(currentHeight) - kJoyBaseR - 4.0f);
            m_joyCurX = f.lx;
            m_joyCurY = f.ly;
            continue;
        }

        // 5. Right half of screen: tap/hold anywhere to jump (or fire in Cannon mode)!
        if (f.lx >= float(currentWidth) * 0.50f) {
            mask |= (1u << KeyCode::SOFTKEY_MIDDLE);
            jumpDown = true;
            jumpTapX = f.lx;
            jumpTapY = f.ly;
        }
    }

    m_touchDownMask = mask;
    if (jumpDown && !m_prevTouchJumpDown) {
        m_jumpRippleX = jumpTapX;
        m_jumpRippleY = jumpTapY;
        m_jumpRippleTimer = 180;
    }
    if (formDown && !m_prevTouchFormDown) {
        onKeyPress(KeyCode::STAR);
    }
    if (pauseDown && !m_prevTouchPauseDown) {
        onKeyPress(KeyCode::SOFTKEY_RIGHT);
    }
    m_prevTouchJumpDown = jumpDown;
    m_prevTouchFormDown = formDown;
    m_prevTouchPauseDown = pauseDown;
}

void BounceGame::onPointerPress(float lx, float ly) {
    m_ptrDown = true;
    m_ptrStartX = m_ptrLastX = lx;
    m_ptrStartY = m_ptrLastY = ly;
    m_ptrDragged = false;
}

void BounceGame::onPointerMove(float lx, float ly) {
    if (!m_ptrDown || m_drawUI == nullptr) return;
    float dy = ly - m_ptrLastY;
    float totalDx = lx - m_ptrStartX;
    float totalDy = ly - m_ptrStartY;
    if (std::abs(totalDx) > 10.0f || std::abs(totalDy) > 10.0f) {
        m_ptrDragged = true;
    }
    if (m_drawUI->uiID == GameScene::MENU_GUIDE || m_drawUI->uiID == GameScene::MENU_HIGH_SCORES) {
        if (std::abs(dy) >= 1.0f) {
            m_drawUI->scrollByPixels(int(-dy));
            m_ptrLastY = ly;
        }
    }
    m_ptrLastX = lx;
}

void BounceGame::onPointerRelease(float lx, float ly) {
    if (!m_ptrDown) return;
    m_ptrDown = false;

    if (m_gameMainState == 2) {
        onKeyPress(KeyCode::SOFTKEY_MIDDLE);
        return;
    }
    if (m_drawUI == nullptr) return;

    // 1. Check horizontal swipe on Chapter Select
    if (m_drawUI->uiID == GameScene::MENU_LEVEL_SELECT && m_ptrDragged) {
        float dx = lx - m_ptrStartX;
        if (dx > 34.0f) {
            cycleLevelSelectLeft(*m_drawUI, true);
            return;
        }
        if (dx < -34.0f) {
            cycleLevelSelectRight(*m_drawUI, true);
            return;
        }
    }

    if (m_ptrDragged) return;

    // 2. Top-right instant Language & Audio pills (hidden during in-game story dialogue)
    if (m_drawUI->uiID != GameScene::INFO_FIELD_MESSAGE && kLangPillRect.contains(lx, ly)) {
        res.setUseChinese(!res.useChinese());
        audio.playSfx(SfxType::MenuClick);
        int curId = m_drawUI->uiID;
        int curSel = m_drawUI->getSelectedOption();
        if (curId == GameScene::INFO_FIELD_MESSAGE) {
            m_reqReloadFieldMsg = false;
        }
        setUI(curId);
        if (curSel >= 0) m_ui.setSelectedOption(curSel);
        return;
    }
    if (m_drawUI->uiID != GameScene::INFO_FIELD_MESSAGE && kAudioPillRect.contains(lx, ly)) {
        bool nextEn = !audio.isEnabled();
        audio.setEnabled(nextEn);
        if (!nextEn) {
            audio.stopMusic();
        } else {
            audio.playSfx(SfxType::MenuClick);
            if (m_gameMainState == 3) audio.playMusic(ResourceID::AUDIO_BGM_TITLE_MID, -1);
        }
        return;
    }

    // 3. Bottom softkey bar hit zones (generous 34px tall tap bar!)
    if (ly >= float(currentHeight - 34)) {
        if (lx < float(currentWidth) * 0.30f && m_softkeyActive[UILayout::SOFTKEY_LEFT]) {
            m_drawUI->handleKeyCode(KeyCode::SOFTKEY_LEFT);
            return;
        }
        if (lx > float(currentWidth) * 0.70f && m_softkeyActive[UILayout::SOFTKEY_RIGHT]) {
            m_drawUI->handleKeyCode(KeyCode::SOFTKEY_RIGHT);
            return;
        }
        if (m_softkeyActive[UILayout::SOFTKEY_CENTER]) {
            m_drawUI->handleKeyCode(KeyCode::SOFTKEY_MIDDLE);
            return;
        }
    }

    // 4. Chapter Select direct tap (left/right arrows or book cover)
    if (m_drawUI->uiID == GameScene::MENU_LEVEL_SELECT) {
        int cx = currentWidth >> 1;
        if (lx < cx - 106) {
            cycleLevelSelectLeft(*m_drawUI, true);
            return;
        }
        if (lx > cx + 106) {
            cycleLevelSelectRight(*m_drawUI, true);
            return;
        }
        // Tapping book cover enters unlocked level!
        if (isLevelUnlocked(m_selectedLevelId) && ly > 36.0f && ly < currentHeight - 34.0f) {
            audio.playSfx(SfxType::MenuClick);
            changeScene(GameScene::ENTER_LEVEL);
            return;
        }
        return;
    }

    // 5. Field message: tap anywhere inside dialogue to dismiss (OK)
    if (m_drawUI->uiID == GameScene::INFO_FIELD_MESSAGE) {
        m_drawUI->handleKeyCode(KeyCode::SOFTKEY_MIDDLE);
        return;
    }

    // 6. Standard UILayout menu items & scroll arrows
    m_drawUI->handleTouchTap(lx, ly);
}

// ============================================================================
// Rendering (HD Vector Terrain + 4x xBRZ Sprites + Classic Storybook UI)
// ============================================================================

int BounceGame::drawStylizedNumber(HdRenderer &r, int x, int y, int value, int anchor, bool leadingZero) {
    bool isSingle = (value < 10 && leadingZero);
    int drawnW = 0;
    int pass = (anchor == Gfx::LEFT) ? 0 : 1;
    int rem = value;
    int xOff = x;
    while (pass < 2) {
        int nw = drawnW;
        if (rem == 0) {
            if (pass == 1) {
                r.drawImageResAnchored(float(xOff), float(y), kNumberFontIDs[0], Gfx::TOP | Gfx::RIGHT);
            }
            nw = drawnW + res.getImageMapParam(kNumberFontIDs[0], ImageMapParam::WIDTH);
        } else {
            while (rem != 0) {
                int16_t imgId = kNumberFontIDs[rem % 10];
                if (pass == 1) {
                    r.drawImageResAnchored(float(xOff - nw), float(y), imgId, Gfx::TOP | Gfx::RIGHT);
                }
                rem /= 10;
                nw += res.getImageMapParam(imgId, ImageMapParam::WIDTH);
            }
        }
        if (pass == 0) {
            xOff += nw;
            nw = 0;
            rem = value;
        }
        pass++;
        drawnW = nw;
    }
    if (!isSingle) return drawnW;
    r.drawImageResAnchored(float(xOff - drawnW), float(y), kNumberFontIDs[0], Gfx::TOP | Gfx::RIGHT);
    return res.getImageMapParam(kNumberFontIDs[0], ImageMapParam::WIDTH) + drawnW;
}

void BounceGame::clearUIBackground(HdRenderer &r) {
    int cx = currentWidth >> 1;
    int bookLeft = cx - 120;
    // Warm mahogany storybook desk extending cleanly across widescreen 533x320!
    r.fillGradientRect(0.0f, 0.0f, float(cx), float(currentHeight), 0x2F1202u, 0x451D04u);
    r.fillGradientRect(float(cx), 0.0f, float(currentWidth - cx), float(currentHeight), 0x5E2601u, 0x3D1802u);
    // Subtle desk highlight seam & soft drop shadow around the 240x320 storybook
    r.fillRectColor(float(bookLeft - 8), 8.0f, 256.0f, 304.0f, 0x36000000u);
    // Original Nokia desk corner textures anchored nicely to the left margin
    r.drawImageRes(float(bookLeft), 0.0f, 4);
    r.drawImageRes(float(bookLeft), 0.0f, 74);
    r.drawImageRes(float(bookLeft), 0.0f, 75);
    r.drawImageRes(float(bookLeft), float(currentHeight), 3);
}

void BounceGame::drawBookFrame(HdRenderer &r, int xpos, int ypos) {
    r.drawImageRes(float(xpos), float(ypos), 331);
    int32_t yparam = res.getCompoundSpriteParamEx(331, 0);
    int xEnd = yparam >> 16;
    int16_t yEnd = static_cast<int16_t>(yparam & 0xFFFF);
    int32_t xparam = res.getCompoundSpriteParamEx(331, 1);
    int xStart = xparam >> 16;
    int16_t yStart = static_cast<int16_t>(xparam & 0xFFFF);
    r.setColor(0xFBF7E3u);
    r.fillRect(float(xpos + xStart), float(ypos + yStart), float(xEnd - xStart), float(yEnd - yStart));
    r.setColor(0x000000u);
    r.fillRect(float((xpos + xStart) - 2), float(ypos + yStart), 4.0f, float(yEnd - yStart));
}

void BounceGame::drawLevelSelectUI(HdRenderer &r, int x, int y, int levelId, int bottomY, int statsY) {
    int ltype = getLevelType(levelId);
    if (ltype == 0) r.drawImageRes(float(x), float(y), 8);
    else if (ltype == 2) r.drawImageRes(float(x), float(y), 380);
    r.drawImageRes(float(x), float(y), kLevelCoverArtIDs[levelId]);

    r.setTextStyle(-3, 1);
    r.setTextColor(0, 0x000000u);

    if (!isLevelUnlocked(levelId)) {
        r.drawImageRes(float(x), float(y), 149);
        if (isBonusLevel(levelId)) {
            int reqEggs = 0;
            for (int i = 0; i < 6; i += 2) {
                if (levelId == kBonusLevelInfo[i]) reqEggs = kBonusLevelInfo[i + 1];
            }
            QString msg = res.getMessage(MessageID::NEED_COLLECT_COUNT, reqEggs);
            int totalW = r.getStrRenderWidth(-3, msg) + 23 + 5;
            int sx = (currentWidth >> 1) - (totalW >> 1);
            r.drawImageResAnchored(float(sx), float(statsY), 102, Gfx::TOP | Gfx::LEFT);
            r.drawText(msg, float(sx + 23 + 5), float(statsY + 3), Gfx::TOP | Gfx::LEFT);
        }
    } else {
        int row1 = r.getFontHeight(-3) + 1;
        int row2 = r.getFontHeight(-3) + 23 + 3;
        QString refScore = res.getMessage(MessageID::SCORE, QStringLiteral("9999"));
        int refW = r.getStrRenderWidth(-3, refScore);
        int myScore = std::max(0, int(getLevelLocalHighScore(levelId)));
        int colX = ((currentWidth >> 1) - (refW >> 1)) - 6;
        QString scoreStr = res.getMessage(MessageID::SCORE, myScore);
        r.drawText(scoreStr, float(colX), float(statsY), Gfx::TOP | Gfx::LEFT);

        if (!isBonusLevel(levelId)) {
            QString eggStr = QString("%1/30").arg(getLevelEggCount(levelId));
            r.drawImageResAnchored(float(colX), float(statsY + row1), 102, Gfx::TOP | Gfx::LEFT);
            r.drawText(eggStr, float(colX + 23 + 11), float(statsY + row1 + 11), Gfx::LEFT | Gfx::VCENTER);
        }
        if (wasLevelBeaten(LevelID::GAME_CLEAR_LEVEL) && !isBonusLevel(levelId)) {
            int cr = getCollectionChallengeRank(levelId);
            int tr = getTimerChallengeRank(levelId);
            QString tStr = formatGameTimer(getLevelClearTime(levelId));
            r.drawImageResAnchored(float(colX), float(statsY + row2), 103, Gfx::TOP | Gfx::LEFT);
            r.drawText(tStr, float(colX + 23 + 11), float(statsY + row2 + 11), Gfx::LEFT | Gfx::VCENTER);
            int trophyX = colX + r.getStrRenderWidth(-3, QStringLiteral("00:00")) + 23 + 22;
            if (cr >= 0) r.drawImageResAnchored(float(trophyX), float(statsY + row1), kTrophyImageIDs[cr], Gfx::TOP | Gfx::LEFT);
            if (tr >= 0) r.drawImageResAnchored(float(trophyX), float(statsY + row2), kTrophyImageIDs[tr], Gfx::TOP | Gfx::LEFT);
        }
    }

    r.setTextStyle(-2, 3);
    r.setTextColor(0, 0xFF7800u);
    r.setTextColor(1, 0x000000u);
    QString chStr = isBonusLevel(levelId)
        ? res.getMessage(MessageID::UI_CHAPTERNO_BONUS, getLevelChapterNumber(levelId))
        : res.getMessage(MessageID::UI_CHAPTERNO_STD, getLevelChapterNumber(levelId));
    r.drawText(chStr, float(x), float(bottomY - r.getFontHeight(-2)), Gfx::BOTTOM | Gfx::HCENTER);
    r.drawText(res.getMessage(kLevelNameMsgIDs[levelId]), float(x), float(bottomY), Gfx::BOTTOM | Gfx::HCENTER);
}

bool BounceGame::drawUIGraphics(UILayout &layout, int type, int xpos, int ypos, int width, int height) {
    HdRenderer &r = renderer;
    int delta = updateDelta * updatesPerDraw;

    bool isIngamePopup = (layout.uiID == GameScene::INFO_FIELD_MESSAGE ||
                          layout.uiID == GameScene::MENU_PAUSE ||
                          layout.uiID == GameScene::CONFIRM_RESTART_LEVEL ||
                          layout.uiID == GameScene::CONFIRM_RETURN_LEVEL_SELECT ||
                          layout.uiID == GameScene::CONFIRM_EXIT_LEVEL);

    if (isIngamePopup && type == 1) {
        r.fillRectColor(float(xpos), float(ypos), float(width), float(height), 0x88000000u);
        r.drawImageRes(float(xpos), float(ypos), 311);
        r.drawImageRes(float(xpos + width), float(ypos), 312);
        r.drawImageRes(float(xpos), float(ypos + height), 309);
        r.drawImageRes(float(xpos + width), float(ypos + height), 310);
        int skbH = getSoftkeyBarHeight();
        r.fillRectColor(0.0f, float(currentHeight - skbH), float(currentWidth), float(skbH), 0x66000000u);
        return false;
    }

    if (layout.uiID == GameScene::MENU_LEVEL_SELECT) {
        if (type == 1) {
            clearUIBackground(r);
            int cx = currentWidth >> 1;
            int cy = currentHeight >> 1;
            int bottomY = static_cast<int16_t>(res.getCompoundSpriteParamEx(331, 2) & 0xFFFF) + cy;
            int statsY = static_cast<int16_t>(res.getCompoundSpriteParamEx(331, 3) & 0xFFFF) + cy;
            int sanityH = 10 + r.getFontHeight(-3) * 3;
            if (sanityH > bottomY) bottomY = sanityH + 2;

            drawBookFrame(r, cx, cy);

            // Book-adjacent widescreen left/right page arrows (also tappable!)
            int arrowDist = 132;
            if (m_selectedLevelId > 0) {
                r.drawImageResAnchored(float(cx - arrowDist), float(cy), 326, Gfx::RIGHT | Gfx::VCENTER);
            }
            if (m_selectedLevelId < LevelID::LEVEL_IDX_MAX - 1) {
                r.drawImageResAnchored(float(cx + arrowDist), float(cy), 2, Gfx::LEFT | Gfx::VCENTER);
            }

            int topLvl = m_selectedLevelId;
            int botLvl = m_selectedLevelId;
            if (m_bookAnimTime < m_targetBookAnimTime) {
                m_bookAnimTime = std::min(m_targetBookAnimTime, m_bookAnimTime + delta);
                topLvl = m_selectedLevelId;
                botLvl = m_lastSelectedLevelId;
            } else if (m_bookAnimTime > m_targetBookAnimTime) {
                m_bookAnimTime = std::max(m_targetBookAnimTime, m_bookAnimTime - delta);
                topLvl = m_lastSelectedLevelId;
                botLvl = m_selectedLevelId;
            }

            if (m_bookAnimTime > 400 && m_bookAnimTime < 650) {
                drawLevelSelectUI(r, cx, cy, topLvl, bottomY, statsY);
                r.drawAnimatedImageRes(float(cx), float(cy), 442, ((m_bookAnimTime - 400) << 1) / 250);
            } else if (m_bookAnimTime > 400 || m_bookAnimTime <= 0) {
                drawLevelSelectUI(r, cx, cy, m_selectedLevelId, bottomY, statsY);
            } else {
                int i12 = ((cx - 119) - 239) + 22;
                int i13 = (cx + 120) - 30;
                int i14 = (cx - 119) + 22;
                int splitStart = i12 + ((((i13 - 25) - i12) * m_bookAnimTime) / 400);
                int splitEnd = (((i13 - i14) * m_bookAnimTime) / 400) + i14;
                int pageTop = (cy - 158) - 3;
                r.setClip(0, 0, std::max(0, splitStart + 3), currentHeight);
                drawLevelSelectUI(r, cx, cy, topLvl, bottomY, statsY);
                r.setClip(std::max(0, splitEnd - 2), 0, currentWidth - std::max(0, splitEnd - 2), currentHeight);
                drawLevelSelectUI(r, cx, cy, botLvl, bottomY, statsY);
                r.resetClip();
                r.drawImageRes(float(splitStart), float(pageTop), 377);
                int midW = ((splitEnd - splitStart) - 12) - 13;
                if (midW > 0) {
                    r.setColor(0xEAE6CCu);
                    r.fillRect(float(splitStart + 12), float(pageTop), float(midW), 295.0f);
                    r.setColor(0x000000u);
                    r.fillRect(float(splitStart + 12), float(pageTop), float(midW), 1.0f);
                    r.fillRect(float(splitStart + 12), float(((pageTop + 307) - 1) - 12), float(midW), 1.0f);
                }
                r.drawImageRes(float(midW + splitStart + 12), float(pageTop), 378);
                r.drawImageRes(float(cx), float(cy), 376);
            }

            // Total collected eggs counter top-left
            r.setTextStyle(-3, 3);
            r.setTextColor(0, 0xFF7800u);
            r.setTextColor(1, 0x000000u);
            r.drawImageRes(10.0f, 9.0f, 102);
            r.drawText(QString("%1/450").arg(getTotalEggCount()), 42.0f, 11.0f, Gfx::TOP | Gfx::LEFT);

            int skbH = getSoftkeyBarHeight();
            r.fillRectColor(0.0f, float(currentHeight - skbH), float(currentWidth), float(skbH), 0x55000000u);
        }
        return false;
    }

    if (isIngamePopup || layout.uiID == 15 || type != 1) {
        if (type == 1) {
            int skbH = getSoftkeyBarHeight();
            r.fillRectColor(0.0f, float(currentHeight - skbH), float(currentWidth), float(skbH), 0x55000000u);
        }
        if (type == 4 || type == 2 || type == 9) return false;
        if (isIngamePopup || type != 10) return true;

        // Animated bouncy orange selection arrows beside focused menu option!
        r.resetClip();
        int disp = (SIN_COS_TABLE[(nowMs() >> 1) % 360] * 5) / 360;
        r.drawImageResAnchored(float(((xpos - 5) - 4) + disp), float((height >> 1) + ypos), 2, Gfx::RIGHT | Gfx::VCENTER);
        r.drawImageResAnchored(float((((xpos + width) + 5) + 4) - disp), float((height >> 1) + ypos), 326, Gfx::LEFT | Gfx::VCENTER);
        return false;
    }

    // Classic embossed leather Title Cover (MENU_TITLE) or open Storybook Frame (Guide/HighScores/etc.)
    clearUIBackground(r);
    int cx = currentWidth >> 1;
    int cy = currentHeight >> 1;
    if (layout.uiID == GameScene::MENU_TITLE) {
        int32_t b3 = res.getCompoundSpriteParamEx(332, 0);
        int i22 = b3 >> 16;
        int16_t s = static_cast<int16_t>(b3 & 0xFFFF);
        int32_t b4 = res.getCompoundSpriteParamEx(332, 1);
        int i23 = b4 >> 16;
        int16_t b4y = static_cast<int16_t>(b4 & 0xFFFF);
        int i24 = cx - 117;
        int i25 = cy - 157;
        int i26 = (cx + i23) - i24;

        r.setColor(0x644330u);
        r.fillRect(float(cx + i22), float(cy + s), float(i23 - i22), float(b4y - s));
        r.drawImageRes(float(cx), float(cy), 332);

        r.setColor(0x55270Fu);
        r.drawRect(float(i24 + 2), float(i25 + 2), float(i26 - 4), 296.0f);
        r.drawRect(float(i24 + 3), float(i25 + 3), float(i26 - 6), 294.0f);
        r.setColor(0x371909u);
        r.drawRect(float(i24), float(i25), float(i26), 300.0f);
        r.drawRect(float(i24 + 1), float(i25 + 1), float(i26 - 2), 298.0f);

        r.drawImageResTransformed(float(((cx + i26) - 117) + 2), float((cy - 157) - 2), 12, Gfx::TOP | Gfx::RIGHT, Gfx::TRANS_ROT270);
        r.drawImageResAnchored(float(((cx + i26) - 117) + 2), float(((cy + 300) - 157) + 2), 12, Gfx::BOTTOM | Gfx::RIGHT);
        r.drawImageResAnchored(float(i24 - 5), float(cy - 75), 15, Gfx::LEFT | Gfx::VCENTER);
        r.drawImageResAnchored(float(i24 - 5), float(cy + 75), 15, Gfx::LEFT | Gfx::VCENTER);
    } else {
        drawBookFrame(r, cx, cy);
    }
    int skbH = getSoftkeyBarHeight();
    r.fillRectColor(0.0f, float(currentHeight - skbH), float(currentWidth), float(skbH), 0x55000000u);
    return false;
}

void BounceGame::drawBGParallax(HdRenderer &r, const int16_t *imageIDs, int imgCount,
                                int moveSpeedNum, int moveSpeedDenom, int xStep, int xRange,
                                int yBase, int yRange, int count, int32_t stripeFillColor) {
    if (imgCount <= 0 || count <= 0) return;
    if (static_cast<int>(m_parallaxXOffsets.size()) < count + 1) {
        m_parallaxXOffsets.resize(count + 1, 0);
        m_parallaxYOffsets.resize(count + 1, 0);
        m_parallaxImageIndices.resize(count + 1, 0);
    }
    m_parallaxXOffsets[0] = 0;
    m_parallaxYOffsets[0] = (yRange != 0 ? (rng.nextInt() % yRange) : 0) + yBase;
    m_parallaxImageIndices[0] = 0;
    for (int i = 1; i <= count; ++i) {
        int step = (xRange != 0) ? std::abs(rng.nextInt() % xRange) : 0;
        m_parallaxXOffsets[i] = step + m_parallaxXOffsets[i - 1] + xStep;
        int yOff = (yRange != 0) ? (rng.nextInt() % yRange) : 0;
        m_parallaxYOffsets[i] = yOff + yBase;
        m_parallaxImageIndices[i] = std::abs(rng.nextInt() % imgCount);
    }
    int groupW = std::max(1, m_parallaxXOffsets[count]);
    int64_t camShiftX = (int64_t((GameObject::cameraMatrix.translationX >> 16) + 33000) * GameObject::screenSpaceMatrix.m00) >> 16;
    int baseX = groupW - static_cast<int>((camShiftX * moveSpeedNum / moveSpeedDenom) % groupW);
    int64_t camShiftY = (int64_t((GameObject::cameraMatrix.translationY - m_parallaxBaseCamY) >> 16) * GameObject::screenSpaceMatrix.m00) >> 16;
    int baseY = currentHeight + static_cast<int>(camShiftY * moveSpeedNum / moveSpeedDenom);

    for (int i = 0; i < count; ++i) {
        int img = imageIDs[m_parallaxImageIndices[i] % imgCount];
        int py = m_parallaxYOffsets[i] + baseY;
        // Draw seamlessly across full 533px widescreen horizon
        for (int tile = -2; tile <= 1; ++tile) {
            int px = m_parallaxXOffsets[i] + baseX + tile * groupW;
            if (px > -260 && px < currentWidth + 260) {
                r.drawImageRes(float(px), float(py), img, true);
            }
        }
    }
    if (stripeFillColor != -1) {
        r.setColor(getStolenColorIfApplicable(static_cast<uint32_t>(stripeFillColor)));
        int fillY = m_parallaxYOffsets[0] + baseY;
        if (fillY < currentHeight) {
            r.fillRect(0.0f, float(fillY), float(currentWidth), float(currentHeight - fillY));
        }
    }
}

void BounceGame::drawSoftkeyBar(HdRenderer &r) {
    r.resetClip();
    for (int i = 0; i < 3; ++i) {
        if (!m_softkeyActive[i]) continue;
        int anchor = Gfx::BOTTOM | Gfx::HCENTER;
        float xpos = float(currentWidth >> 1);
        float ypos = float(currentHeight - 2);
        if (i == UILayout::SOFTKEY_RIGHT) {
            anchor = Gfx::BOTTOM | Gfx::RIGHT;
            xpos = float(currentWidth - 8);
        } else if (i == UILayout::SOFTKEY_LEFT) {
            anchor = Gfx::BOTTOM | Gfx::LEFT;
            xpos = 8.0f;
        }
        if (m_softkeyTypes[i] == 1) {
            // Original in-game pause icon omitted on bottom-right since we draw clean top-center pause pill
            continue;
        }
        if (!m_softkeyTexts[i].isEmpty()) {
            r.setTextStyle(-3, 3);
            r.setTextColor(0, 0xFF7800u);
            r.setTextColor(1, 0x000000u);
            r.drawText(m_softkeyTexts[i], xpos, ypos, anchor);
        }
    }
}

void BounceGame::drawRoundedPill(HdRenderer &r, float x, float y, float w, float h, uint32_t bgArgb, uint32_t borderArgb) {
    r.fillRectColor(x, y, w, h, bgArgb);
    r.setColor(borderArgb);
    r.drawRect(x, y, w - 1.0f, h - 1.0f, 1.0f);
}

void BounceGame::drawMenuTopPills(HdRenderer &r) {
    r.resetClip();
    // Language toggle pill ("中文" / "EN")
    drawRoundedPill(r, kLangPillRect.x, kLangPillRect.y, kLangPillRect.w, kLangPillRect.h, 0xAA2B1204u, 0xFFE89B3Cu);
    r.setTextStyle(-3, 2);
    r.setTextColor(0, 0xFFE6B0u);
    r.setTextColor(1, 0x000000u);
    r.drawText(res.useChinese() ? QStringLiteral("中/EN") : QStringLiteral("EN/中"),
               kLangPillRect.x + kLangPillRect.w * 0.5f,
               kLangPillRect.y + kLangPillRect.h * 0.5f,
               Gfx::HCENTER | Gfx::VCENTER);

    // Audio toggle pill
    drawRoundedPill(r, kAudioPillRect.x, kAudioPillRect.y, kAudioPillRect.w, kAudioPillRect.h,
                    audio.isEnabled() ? 0xAA2B1204u : 0xAA441111u,
                    audio.isEnabled() ? 0xFFE89B3Cu : 0xFFAA5555u);
    r.setTextColor(0, audio.isEnabled() ? 0xAEE13Cu : 0xFF7766u);
    r.drawText(audio.isEnabled() ? QStringLiteral("音开") : QStringLiteral("静音"),
               kAudioPillRect.x + kAudioPillRect.w * 0.5f,
               kAudioPillRect.y + kAudioPillRect.h * 0.5f,
               Gfx::HCENTER | Gfx::VCENTER);
}

void BounceGame::drawTouchControlsHUD(HdRenderer &r) {
    r.resetClip();
    // Top-center subtle Pause button
    drawRoundedPill(r, kPausePillRect.x, kPausePillRect.y, kPausePillRect.w, kPausePillRect.h, 0x66000000u, 0xAAFFAA44u);
    r.setTextStyle(-3, 2);
    r.setTextColor(0, 0xFFFFFFu);
    r.setTextColor(1, 0x000000u);
    r.drawText(res.useChinese() ? QStringLiteral("暂停") : QStringLiteral("||"),
               kPausePillRect.x + kPausePillRect.w * 0.5f,
               kPausePillRect.y + kPausePillRect.h * 0.5f,
               Gfx::HCENTER | Gfx::VCENTER);

    if (!showTouchOverlay) return;
    if (EventObject::eventVars[1] == CONTROLLER_DISABLED || EventObject::eventVars[1] == CONTROLLER_FROZEN) return;

    bool inCannon = (EventObject::eventVars[1] == CONTROLLER_CANNON);

    // 1. Minimal floating thumb dot on left half — ONLY visible under user's finger while dragging (no outer disc!)
    if (m_joyActive) {
        bool activeDir = checkButton(inCannon ? KeyCode::UP : KeyCode::LEFT) ||
                         checkButton(inCannon ? KeyCode::DOWN : KeyCode::RIGHT);
        r.fillCircle(m_joyCurX, m_joyCurY, kJoyKnobR, activeDir ? 0xAAFF8F00u : 0x66FFFFFFu);
        r.drawCircleOutline(m_joyCurX, m_joyCurY, kJoyKnobR, 1.4f, 0xEEFFFFFFu);
    }

    // 2. Brief tactile ripple where user tapped right half to jump/fire
    if (m_jumpRippleTimer > 0) {
        float u = 1.0f - float(m_jumpRippleTimer) / 180.0f;
        uint32_t alpha = static_cast<uint32_t>(std::clamp(1.0f - u, 0.0f, 1.0f) * 165.0f);
        float rad = 11.0f + u * 18.0f;
        r.drawCircleOutline(m_jumpRippleX, m_jumpRippleY, rad, 1.6f, (alpha << 24) | 0xFFCC66u);
    }

    // 3. Contextual FORM SWITCH button — ONLY shown once Bumpy Rock or Wolly is unlocked!
    if (!inCannon && getUnlockedFormeCount() > 0 && bounceObj) {
        uint32_t formBg = 0x77D32F2Fu;
        uint32_t formRim = 0xEEFF8A80u;
        QString formLbl = res.useChinese() ? QStringLiteral("红球") : QStringLiteral("RED");
        if (bounceObj->ballForme == BounceObject::FORME_BUMPY_CRACKS) {
            formBg = 0x886D4C41u;
            formRim = 0xEED7CCC8u;
            formLbl = res.useChinese() ? QStringLiteral("石球") : QStringLiteral("ROCK");
        } else if (bounceObj->ballForme == BounceObject::FORME_WOLLY) {
            formBg = 0x880288D1u;
            formRim = 0xEE81D4FAu;
            formLbl = res.useChinese() ? QStringLiteral("气球") : QStringLiteral("BALL");
        }
        r.fillCircle(kBtnFormCX, kBtnFormCY, kBtnFormR, formBg);
        r.drawCircleOutline(kBtnFormCX, kBtnFormCY, kBtnFormR, 1.6f, formRim);
        r.setTextStyle(-3, 2);
        r.setTextColor(0, 0xFFFFFFu);
        r.setTextColor(1, 0x000000u);
        r.drawText(formLbl, kBtnFormCX, kBtnFormCY, Gfx::HCENTER | Gfx::VCENTER);
    }
}

void BounceGame::renderFrame(int physW, int physH, bool rotate90CW) {
    renderer.beginFrame(physW, physH, rotate90CW);

    if (m_gameMainState == 2) {
        // Splash screen (white background + centered 4x HD Rovio/Nokia splash logo)
        renderer.setColor(0xFFFFFFu);
        renderer.fillRect(0.0f, 0.0f, float(currentWidth), float(currentHeight));
        int splashId = 1;
        float sx = float((currentWidth - res.getImageMapParam(splashId, ImageMapParam::WIDTH)) / 2 +
                         res.getImageMapParam(splashId, ImageMapParam::ORIGIN_X));
        float sy = float((currentHeight - res.getImageMapParam(splashId, ImageMapParam::HEIGHT)) / 2 +
                         res.getImageMapParam(splashId, ImageMapParam::ORIGIN_Y));
        renderer.drawImageRes(sx, sy, splashId);
        renderer.endFrame();
        return;
    }

    if (m_gameMainState == 4) {
        // 1. GPU Smooth Sky Gradient (Act 1 / Act 2 / Act 3 / Bonus)
        int ltype = getLevelType(currentLevel);
        uint32_t topCol = 0x529B66u; // 5413606 = 0x529B66 (wait: 5413606 = 0x529B66? Let's use exact int values!)
        uint32_t botCol = 0x71D5FFu; // 7460351 = 0x71D5FF
        topCol = 5413606u;
        botCol = 7460351u;
        if (ltype == 1) {
            topCol = 7263689u;
            botCol = 10485759u;
        } else if (ltype == 2) {
            topCol = 7737588u;
            botCol = 131610u;
        }
        if (isBonusLevel(currentLevel)) {
            topCol = 0xB400BDu;
            botCol = 0xFD8C13u;
        }
        topCol = getStolenColorIfApplicable(topCol);
        botCol = getStolenColorIfApplicable(botCol);
        renderer.fillGradientRect(0.0f, 0.0f, float(currentWidth), float(currentHeight), topCol, botCol);

        // 2. Parallax Horizon Layers (with GPU Stolen-Color shader active!)
        renderer.setStolenColorMode(isEffectiveStolenColor());
        int pscale = (currentWidth + 239) / 240;
        rng.setSeed(static_cast<uint64_t>(currentLevel + 1));
        if (ltype == 2) {
            drawBGParallax(renderer, kAct3Sky, 1, 5, 100, 600, 100, -80, 50, 2 * pscale, -1);
            drawBGParallax(renderer, kAct3Far, 1, 20, 100, std::max(1, res.getImageMapParam(kAct3Far[0], ImageMapParam::WIDTH)), 0, -50, 0, 3 * pscale, 0x15113C);
            drawBGParallax(renderer, kAct3Mid, 1, 50, 100, std::max(1, res.getImageMapParam(kAct3Mid[0], ImageMapParam::WIDTH)), 0, -30, 0, 3 * pscale, 0x02021A);
        } else if (ltype == 1) {
            drawBGParallax(renderer, kAct2Far, 2, 20, 100, 200, 140, -200, 200, 5 * pscale, -1);
            drawBGParallax(renderer, kAct2Mid, 1, 50, 100, 100, 70, -70, 300, 5 * pscale, -1);
            drawBGParallax(renderer, kAct2Near, 1, 80, 100, 150, 100, -70, 300, 5 * pscale, -1);
        } else {
            drawBGParallax(renderer, kAct1Far, 1, 20, 100, 200, 140, -200, 200, 5 * pscale, -1);
            drawBGParallax(renderer, kAct1Mid, 1, 50, 100, 100, 70, -70, 300, 5 * pscale, -1);
            drawBGParallax(renderer, kAct1Near, 1, 80, 100, 150, 100, -70, 300, 5 * pscale, -1);
        }
        rng.setSeed(static_cast<uint64_t>(nowMs()));

        // 3. Full Level Scene Tree (GeometryObject HD vector meshes, Sprites, Water, Enemies, Bounce, Particles)
        if (rootLevelObj) {
            GameObject::drawSceneTree(rootLevelObj, renderer);
        }
        renderer.setStolenColorMode(false);
        renderer.resetClip();

        // 4. Classic Top Egg & Timer HUD (4x HD)
        renderer.drawImageRes(2.0f, 2.0f, 102);
        int eggLimitX = drawStylizedNumber(renderer, 34, 9, eggCount, Gfx::LEFT, false) + 34;
        renderer.drawImageRes(float(eggLimitX), 9.0f, 101);
        drawStylizedNumber(renderer, eggLimitX + 9, 9, m_bonusLevelEggLimit, Gfx::LEFT, false);

        renderer.drawImageRes(float(currentWidth - 4), 2.0f, 103);
        int secTotal = levelTimer / 1000;
        int mm = secTotal / 60;
        int ss = secTotal % 60;
        int secX = currentWidth - 36;
        int minX = secX - drawStylizedNumber(renderer, secX, 9, ss, Gfx::RIGHT, true);
        renderer.drawImageResAnchored(float(minX), 9.0f, 100, Gfx::TOP | Gfx::RIGHT);
        drawStylizedNumber(renderer, minX - 5, 9, mm, Gfx::RIGHT, false);

        m_isFlashToOtherColorMode = false;

        // 5. Touch HUD when actively playing (no modal popup open)
        if (m_drawUI == nullptr) {
            drawTouchControlsHUD(renderer);
        }
    }

    if (m_drawUI != nullptr) {
        m_drawUI->draw(renderer);
        if (m_drawUI->uiID != GameScene::INFO_FIELD_MESSAGE) {
            drawMenuTopPills(renderer);
        }
    }

    drawSoftkeyBar(renderer);
    renderer.endFrame();
}

} // namespace bt
