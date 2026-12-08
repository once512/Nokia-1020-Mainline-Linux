#pragma once
// Nokia Bounce Tales (2008) — Native C++17 / Qt6 OpenGL ES 2.0 HD Engine
// Complete 1:1 port of BounceGame + GameRuntime state machine, level loader,
// parallax background, stolen colors, storybook UI, save persistence, and multi-touch HUD.

#include "bt_audio.h"
#include "bt_objects.h"
#include "bt_renderer.h"
#include "bt_resources.h"
#include "bt_types.h"
#include "bt_ui.h"

#include <QString>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bt {

struct TouchFinger {
    int id = 0;
    float lx = 0.0f;
    float ly = 0.0f;
};

class BounceGame {
public:
    static constexpr int CONTROLLER_NORMAL   = 0;
    static constexpr int CONTROLLER_CANNON   = 1;
    static constexpr int CONTROLLER_DISABLED = 2;
    static constexpr int CONTROLLER_FROZEN   = 3;

    static constexpr int PLAYER_STATE_PLAY        = 0;
    static constexpr int PLAYER_STATE_LOSE        = 1;
    static constexpr int PLAYER_STATE_WIN         = 2;
    static constexpr int PLAYER_STATE_LOSE_UPDATE = 3;
    static constexpr int PLAYER_STATE_WIN_UPDATE  = 4;

    static constexpr int CANNON_LEVEL_INDEX = 15;

    static int16_t SIN_COS_TABLE[360];

    // Core subsystems
    ResourceManager res;
    AudioEngine audio;
    HdRenderer renderer;
    JavaRandom rng;

    // Logical viewport & timing (exact 533x320 widescreen @ 2.4x HD = 1280x768)
    int currentWidth = HdRenderer::kLogicalW;
    int currentHeight = HdRenderer::kLogicalH;
    int updateDelta = 8;
    int updatesPerDraw = 2;

    // Active level state (accessed directly by bt_objects.cpp)
    int currentLevel = 0;
    int levelTimer = 0;
    int eggCount = 0;
    int exitWaitTimer = 0;
    int32_t checkpointPosX = 0;
    int32_t checkpointPosY = 0;
    int32_t deathBaseY = 0;
    bool levelPaused = false;
    bool waterSingletonFlag = false;
    bool reqCameraSnap = false;
    bool isSuperBounceUnlocked = false;
    bool reqQuit = false;

    // Scene objects & ownership
    GameObject dummyParentObj;
    std::vector<std::unique_ptr<GameObject>> ownedLevelObjects;
    std::vector<EventObject*> events;
    std::vector<std::unique_ptr<GameObject>> cannonModels;
    GameObject *rootLevelObj = nullptr;
    BounceObject *bounceObj = nullptr;
    CannonObject *currentCannon = nullptr;
    std::unique_ptr<EggObject> enemyDeadEgg;

    // 9 Particle systems
    std::unique_ptr<ParticleObject> winParticle;
    std::unique_ptr<ParticleObject> waterSplashParticle;
    std::unique_ptr<ParticleObject> bubbleParticle;
    std::unique_ptr<ParticleObject> superBounceParticle;
    std::unique_ptr<ParticleObject> cannonParticle;
    std::unique_ptr<ParticleObject> eggCollectParticle;
    std::unique_ptr<ParticleObject> enemyDeathParticle;
    std::unique_ptr<ParticleObject> colorMachineDestroyParticle;
    std::unique_ptr<ParticleObject> airTunnelParticle;

    // Options
    bool showTouchOverlay = true;

    BounceGame();
    ~BounceGame();

    bool init(const std::string &packDir, bool useChinese, int startLevel = -1, bool unlockAll = false);
    bool smokeTestAllLevels(); // Headless parser & integrity test for all 16 RLEF files

    void tickFrame(int elapsedMs);
    void renderFrame(int physW, int physH, bool rotate90CW);

    // Input (keyboard + multi-touch)
    void onKeyPress(int keyCode);
    void onKeyRelease(int keyCode);
    void onTouchUpdate(const std::vector<TouchFinger> &fingers);
    void onPointerPress(float lx, float ly);
    void onPointerMove(float lx, float ly);
    void onPointerRelease(float lx, float ly);

    // Public game helpers (called by bt_objects.cpp and bt_ui.cpp)
    static int getLevelType(int levelId);
    static bool isBonusLevel(int levelId);
    static void setPlayerState(int state);
    static int getPlayerState();

    bool isEffectiveStolenColor() const;
    uint32_t getStolenColorIfApplicable(uint32_t argb) const;

    bool wasLevelBeaten(int levelId) const;
    bool isLevelUnlocked(int levelId) const;
    int getUnlockedFormeCount() const;
    void pushFieldMessage(int msgId);

    // UI callbacks (called by bt_ui.cpp)
    void setSoftkey(int idx, const QString &text, int type, bool active);
    void resetSoftkeys();
    int getSoftkeyBarHeight() const;
    bool drawUIGraphics(UILayout &layout, int type, int xpos, int ypos, int width, int height);
    void changeScene(int sceneId);

    int gameMainState() const { return m_gameMainState; }
    bool isInMenu() const { return m_drawUI != nullptr; }

private:
    static void generateSinCosTable();
    static QString getLevelChapterNumber(int levelId);
    static QString formatGameTimer(int seconds);
    int getLevelMusicID() const;

    // Save data (exact 60 x int16 layout matching original Nokia RMS "game")
    void loadSaveFile();
    void saveSaveFile() const;
    void clearSaveData();
    void unlockLevel(int levelId);
    void debugLevelUnlock(int levelId);
    void updateLevelStats(int levelId, int16_t eggs, int16_t clearSec, int16_t score);
    int getTotalEggCount() const;
    int getLevelEggCount(int levelId) const;
    int getLevelClearTime(int levelId) const;
    int16_t getLevelLocalHighScore(int levelId) const;
    int16_t getLevelGlobalHighScore(int levelId) const;
    int getCollectionChallengeRank(int levelId) const;
    int getTimerChallengeRank(int levelId) const;
    bool checkSuperBounceUnlocked() const;

    // Scene & level lifecycle
    void loadLevelResources(int levelId);
    void loadLevel();
    void unloadLevel();
    void levelEnded();
    void setUI(int uiID);
    void setIngameHID();
    void popFieldMessage();
    void updateLevelStartSoftkeyByUnlock(UILayout &layout);
    void cycleLevelSelectLeft(UILayout &layout, bool updateSoftkeys);
    void cycleLevelSelectRight(UILayout &layout, bool updateSoftkeys);

    // Core simulation
    void stepUpdate();
    void updateEvents();
    void handleKeyPressInternal(int keyCode);
    bool checkButton(int keyCode) const;

    // Rendering helpers
    void clearUIBackground(HdRenderer &r);
    void drawBookFrame(HdRenderer &r, int xpos, int ypos);
    void drawLevelSelectUI(HdRenderer &r, int x, int y, int levelId, int bottomY, int statsY);
    int drawStylizedNumber(HdRenderer &r, int x, int y, int value, int anchor, bool leadingZero);
    void drawBGParallax(HdRenderer &r, const int16_t *imageIDs, int imgCount,
                        int moveSpeedNum, int moveSpeedDenom, int xStep, int xRange,
                        int yBase, int yRange, int count, int32_t stripeFillColor);
    void drawSoftkeyBar(HdRenderer &r);
    void drawMenuTopPills(HdRenderer &r);
    void drawTouchControlsHUD(HdRenderer &r);
    void drawRoundedPill(HdRenderer &r, float x, float y, float w, float h, uint32_t bgArgb, uint32_t borderArgb);

    // State
    int16_t m_levelSaveData[60] = {};
    std::string m_savePath;

    int m_gameMainState = 2; // 2=splash, 3=menu, 4=in-game
    int m_totalGameTime = 0;
    int m_msAccum = 0;
    int64_t m_splashStartMs = 0;
    bool m_isLevelActive = false;
    bool m_isBlockingEvent = false;

    // UI
    UILayout m_ui;
    UILayout *m_drawUI = nullptr;
    int m_exitLevelReturnScene = GameScene::MENU_TITLE;
    int m_lastMenuOption = 0;
    int m_selectedLevelId = 0;
    int m_lastSelectedLevelId = 0;
    int m_bookAnimTime = 0;
    int m_targetBookAnimTime = 0;

    // Softkeys
    QString m_softkeyTexts[3];
    int m_softkeyTypes[3] = {0, 0, 0};
    bool m_softkeyActive[3] = {false, false, false};

    // Stolen colors
    bool m_isFlashToOtherColorMode = false;
    bool m_isColorsAreStolen = false;
    int m_stolenColorsAnimCountdown = 0;
    int m_stolenColorsFlashCountdown = 0;

    // Field messages
    bool m_isFieldMessageShowing = false;
    QString m_lastFieldMsg;
    int m_fieldMessageQueue[5] = {-1, -1, -1, -1, -1};
    int m_fieldMessagePointer = 0;
    QString m_fieldMessageParam;
    bool m_hasFieldMessageParam = false;
    bool m_reqQuitLevelAfterFieldMessage = false;
    bool m_reqReloadFieldMsg = false;

    // Level completion summary
    int m_bonusLevelEggLimit = 30;
    int m_calcScore = 0;
    int m_timerChallengeTrophy = -1;
    int m_collectionChallengeTrophy = -1;
    bool m_wasFinalLevelJustBeaten = false;
    bool m_wasSuperBounceJustUnlocked = false;
    bool m_highScoreBeaten = false;

    // Parallax working buffers
    int32_t m_parallaxBaseCamY = 0;
    std::vector<int> m_parallaxXOffsets;
    std::vector<int> m_parallaxYOffsets;
    std::vector<int> m_parallaxImageIndices;

    // Input bitmasks (keyboard + virtual touch merged)
    uint32_t m_keyDownMask = 0;
    uint32_t m_keyHitMask = 0;
    uint32_t m_touchDownMask = 0;
    uint32_t m_buttonsHeld = 0;
    std::vector<int> m_keyQueue;
    bool m_prevTouchFormDown = false;
    bool m_prevTouchPauseDown = false;
    bool m_prevTouchJumpDown = false;

    // Hidden floating virtual joystick (left half) + subtle right-half jump ripple
    bool m_joyActive = false;
    int m_joyFingerId = -1;
    float m_joyOriginX = 0.0f, m_joyOriginY = 0.0f;
    float m_joyCurX = 0.0f, m_joyCurY = 0.0f;
    float m_jumpRippleX = 0.0f, m_jumpRippleY = 0.0f;
    int m_jumpRippleTimer = 0;

    // Menu pointer / swipe tracking
    bool m_ptrDown = false;
    float m_ptrStartX = 0, m_ptrStartY = 0;
    float m_ptrLastX = 0, m_ptrLastY = 0;
    bool m_ptrDragged = false;

    // Cheat sequence support (000 = unlock all / win level)
    int m_cheatIdx = 0;

    // Active touch fingers (for visual highlight on HUD)
    std::vector<TouchFinger> m_activeFingers;
};

extern BounceGame *gGame;

} // namespace bt
