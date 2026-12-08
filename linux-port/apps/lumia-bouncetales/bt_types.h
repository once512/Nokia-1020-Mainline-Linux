#pragma once
// Nokia Bounce Tales (2008) — Native C++17 / Qt6 OpenGL ES 2.0 HD Engine
// Core fixed-point types, 2D affine Matrix, constants, and exact Java PRNG / binary readers.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace bt {

// === 16.16 Fixed-Point (LP32) ===
namespace LP32 {
    constexpr int32_t ONE = 65536;
    constexpr float SCALE_F = 65536.0f;
    constexpr double SCALE_D = 65536.0;

    inline float toFloat(int32_t v) { return static_cast<float>(v) / SCALE_F; }
    inline int32_t fromFloat(float v) { return static_cast<int32_t>(v * SCALE_F); }
    inline int32_t fromDouble(double v) { return static_cast<int32_t>(v * SCALE_D); }
    inline int32_t fromInt(int32_t v) { return static_cast<int32_t>(static_cast<uint32_t>(v) << 16); }
}

// === Java-compatible 48-bit LCG PRNG (identical parallax placement to 2008 Nokia build) ===
class JavaRandom {
public:
    uint64_t seed = 0;
    explicit JavaRandom(uint64_t s = 1) { setSeed(s); }
    void setSeed(uint64_t s) {
        seed = (s ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1);
    }
    int32_t nextInt() {
        seed = (seed * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1);
        return static_cast<int32_t>(seed >> 16);
    }
};

// === Exact 2D Fixed-Point Affine Matrix (Matrix.java) ===
struct Matrix {
    int32_t m00 = LP32::ONE;
    int32_t m01 = 0;
    int32_t translationX = 0;
    int32_t m10 = 0;
    int32_t m11 = LP32::ONE;
    int32_t translationY = 0;

    static Matrix temp;
    static int32_t vectorMulRslX;
    static int32_t vectorMulRslY;

    static void multMatrices(const Matrix &a, const Matrix &b, Matrix &dest) {
        int32_t _m01 = static_cast<int32_t>(((int64_t(a.m00) * b.m01) + (int64_t(a.m01) * b.m11)) >> 16);
        int32_t _m10 = static_cast<int32_t>(((int64_t(a.m10) * b.m00) + (int64_t(a.m11) * b.m10)) >> 16);
        int32_t _m00 = static_cast<int32_t>(((int64_t(a.m00) * b.m00) + (int64_t(a.m01) * b.m10)) >> 16);
        int32_t _m11 = static_cast<int32_t>(((int64_t(a.m10) * b.m01) + (int64_t(a.m11) * b.m11)) >> 16);
        int32_t _tx = static_cast<int32_t>((((int64_t(a.m00) * b.translationX) + (int64_t(a.m01) * b.translationY)) >> 16) + int64_t(a.translationX));
        int32_t _ty = static_cast<int32_t>((((int64_t(a.m10) * b.translationX) + (int64_t(a.m11) * b.translationY)) >> 16) + int64_t(a.translationY));
        dest.m00 = _m00;
        dest.m01 = _m01;
        dest.translationX = _tx;
        dest.m10 = _m10;
        dest.m11 = _m11;
        dest.translationY = _ty;
    }

    void setFromMatrix(const Matrix &src) {
        m00 = src.m00; m01 = src.m01; translationX = src.translationX;
        m10 = src.m10; m11 = src.m11; translationY = src.translationY;
    }

    void setRotation(float rad) {
        int32_t c = LP32::fromDouble(std::cos(double(rad)));
        int32_t s = LP32::fromDouble(std::sin(double(rad)));
        m00 = c; m01 = -s;
        m10 = s; m11 = c;
    }

    void setScale(int32_t sx, int32_t sy) {
        m00 = sx;
        m11 = sy;
    }

    void mulVector(int32_t x, int32_t y) const {
        vectorMulRslX = static_cast<int32_t>(((int64_t(m00) * x) + (int64_t(m01) * y)) >> 16) + translationX;
        vectorMulRslY = static_cast<int32_t>(((int64_t(m10) * x) + (int64_t(m11) * y)) >> 16) + translationY;
    }

    void mulDirection(int32_t x, int32_t y) const {
        vectorMulRslX = static_cast<int32_t>(((int64_t(m00) * x) + (int64_t(m01) * y)) >> 16);
        vectorMulRslY = static_cast<int32_t>(((int64_t(m10) * x) + (int64_t(m11) * y)) >> 16);
    }

    void mul(const Matrix &other) {
        multMatrices(*this, other, *this);
    }

    bool invert(Matrix &dest) const {
        int64_t det = ((int64_t(m00) * m11) - (int64_t(m01) * m10)) >> 16;
        if (det == 0) return false;
        dest.m00 = static_cast<int32_t>((int64_t(m11) << 16) / det);
        dest.m01 = static_cast<int32_t>((int64_t(m10) << 16) / det);
        dest.m10 = static_cast<int32_t>((int64_t(m01) << 16) / det);
        dest.m11 = static_cast<int32_t>((int64_t(m00) << 16) / det);
        dest.translationX = -static_cast<int32_t>(((int64_t(translationX) * dest.m00) + (int64_t(translationY) * dest.m01)) >> 16);
        dest.translationY = -static_cast<int32_t>(((int64_t(translationX) * dest.m10) + (int64_t(translationY) * dest.m11)) >> 16);
        return true;
    }
};

// === Big-endian binary helpers (exact match to Java DataInputStream) ===
inline int16_t readI16(const uint8_t *b, int off) {
    return static_cast<int16_t>((uint16_t(b[off]) << 8) | uint16_t(b[off + 1]));
}
inline uint16_t readU16(const uint8_t *b, int off) {
    return static_cast<uint16_t>((uint16_t(b[off]) << 8) | uint16_t(b[off + 1]));
}
inline int32_t readI32(const uint8_t *b, int off) {
    return static_cast<int32_t>(
        (uint32_t(b[off]) << 24) | (uint32_t(b[off + 1]) << 16) |
        (uint32_t(b[off + 2]) << 8) | uint32_t(b[off + 3])
    );
}
inline void writeI16(uint8_t *b, int off, int32_t v) {
    b[off]     = static_cast<uint8_t>((v >> 8) & 0xFF);
    b[off + 1] = static_cast<uint8_t>(v & 0xFF);
}
inline void writeI32(uint8_t *b, int off, int32_t v) {
    uint32_t u = static_cast<uint32_t>(v);
    b[off]     = static_cast<uint8_t>((u >> 24) & 0xFF);
    b[off + 1] = static_cast<uint8_t>((u >> 16) & 0xFF);
    b[off + 2] = static_cast<uint8_t>((u >> 8) & 0xFF);
    b[off + 3] = static_cast<uint8_t>(u & 0xFF);
}
inline float intBitsToFloat(int32_t bits) {
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(float));
    return f;
}
inline int32_t floatToIntBits(float f) {
    int32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(int32_t));
    return bits;
}

// === J2ME Graphics & Sprite Constants ===
namespace Gfx {
    constexpr int HCENTER  = 1;
    constexpr int VCENTER  = 2;
    constexpr int LEFT     = 4;
    constexpr int RIGHT    = 8;
    constexpr int TOP      = 16;
    constexpr int BOTTOM   = 32;
    constexpr int BASELINE = 64;

    constexpr int TRANS_NONE          = 0;
    constexpr int TRANS_MIRROR_ROT180 = 1;
    constexpr int TRANS_MIRROR        = 2;
    constexpr int TRANS_ROT180        = 3;
    constexpr int TRANS_MIRROR_ROT270 = 4;
    constexpr int TRANS_ROT90         = 5;
    constexpr int TRANS_ROT270        = 6;
    constexpr int TRANS_MIRROR_ROT90  = 7;
}

namespace ResourceType {
    constexpr uint8_t IMAGE   = 2;
    constexpr uint8_t MIDI    = 3;
    constexpr uint8_t STRINGS = 4;
    constexpr uint8_t LAYOUT  = 5;
    constexpr uint8_t LEVEL   = 8;
}

namespace ResourceID {
    constexpr int16_t GRAPHICS_OBJFRIEND_RES = 0;
    constexpr int16_t GRAPHICS_BALLPARTS_RES = 1;
    constexpr int16_t GRAPHICS_BALLHIGHLIGHT_RES = 2;
    constexpr int16_t GRAPHICS_OBJSTONEWALL_RES = 3;
    constexpr int16_t GRAPHICS_OBJCANNON_RES = 4;
    constexpr int16_t GRAPHICS_OBJLEVER_RES = 5;
    constexpr int16_t GRAPHICS_OBJDOOR_RES = 6;
    constexpr int16_t GRAPHICS_SPLASHLOGO_RES = 7;
    constexpr int16_t GRAPHICS_LEVELACT03_RES = 8;
    constexpr int16_t GRAPHICS_UIARROWS_RES = 9;
    constexpr int16_t GRAPHICS_UIMAINMENU_RES = 10;
    constexpr int16_t GRAPHICS_LEVELACT02_RES = 11;
    constexpr int16_t GRAPHICS_LEVELACT01_RES = 12;
    constexpr int16_t GRAPHICS_UILEVELSELECT_RES = 13;
    constexpr int16_t GRAPHICS_UILEVELSTATS_RES = 14;
    constexpr int16_t GRAPHICS_UINUMBERFONT_RES = 15;
    constexpr int16_t GRAPHICS_OBJHYPNOTOID_RES = 16;
    constexpr int16_t GRAPHICS_OBJCOLORMACHINE_RES = 17;
    constexpr int16_t GRAPHICS_OBJCOLORMACHINEBROKEN_RES = 18;
    constexpr int16_t GRAPHICS_ENEMY02MOLE_RES = 19;
    constexpr int16_t GRAPHICS_ENEMY00CANDLE_RES = 20;
    constexpr int16_t GRAPHICS_PARTICLECOMMON_RES = 21;
    constexpr int16_t GRAPHICS_OBJEGG_RES = 22;
    constexpr int16_t GRAPHICS_BALLBUMPYCRACKS_RES = 23;
    constexpr int16_t GRAPHICS_OBJSIGNBOARD_RES = 24;
    constexpr int16_t GRAPHICS_OBJSPIKE_RES = 25;
    constexpr int16_t GRAPHICS_UIPAUSEMENU_RES = 26;
    constexpr int16_t GRAPHICS_PARTICLESPLASH_RES = 27;
    constexpr int16_t AUDIO_BGM_TITLE_MID = 28;
    constexpr int16_t AUDIO_BGM_LEVEL_ACT01_MID = 29;
    constexpr int16_t AUDIO_BGM_LEVEL_ACT02_MID = 30;
    constexpr int16_t AUDIO_BGM_LEVEL_ACT03_MID = 31;
    constexpr int16_t AUDIO_BGM_LEVEL_BOSS_MID = 32;
    constexpr int16_t AUDIO_ME_LOSE_MID = 33;
    constexpr int16_t AUDIO_ME_WIN_MID = 34;
    constexpr int16_t AUDIO_BGM_LEVEL_BONUS_MID = 35;
    constexpr int16_t LAYOUT_INFOLAYOUT_RES = 36;
    constexpr int16_t LAYOUT_MENULAYOUTA_RES = 37;
    constexpr int16_t LAYOUT_MENULAYOUTB_RES = 38;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN01_RLEF = 39;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN02_RLEF = 40;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN03_RLEF = 41;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN04_RLEF = 42;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN05_RLEF = 43;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN06_RLEF = 44;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN07_RLEF = 45;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN08_RLEF = 46;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN09_RLEF = 47;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN10_RLEF = 48;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN11_RLEF = 49;
    constexpr int16_t LEVELS_LEVEL_CAMPAIGN12_RLEF = 50;
    constexpr int16_t LEVELS_LEVEL_EXTRA01_RLEF = 51;
    constexpr int16_t LEVELS_LEVEL_EXTRA02_RLEF = 52;
    constexpr int16_t LEVELS_LEVEL_EXTRA03_RLEF = 53;
    constexpr int16_t LEVELS_LEVEL_OBJ01_CANNON_RLEF = 54;
}

namespace LevelID {
    constexpr int MISTY_MORNING = 0;
    constexpr int UNFRIENDLY_FRIENDS = 1;
    constexpr int SEEKING_ANSWERS = 2;
    constexpr int BUMPY_CRACKS = 3;
    constexpr int SECRET_STALKWAY = 4;
    constexpr int INTO_THE_MINES = 5;
    constexpr int A_GLOOMY_PATH = 6;
    constexpr int RUMBLING_SOUNDS = 7;
    constexpr int TRAPPED_IN_MACHINE = 8;
    constexpr int TUNNEL_OF_TREASURES = 9;
    constexpr int WICKED_CIRCUS = 10;
    constexpr int HUNTING_COLOURS = 11;
    constexpr int ALMOST_THERE = 12;
    constexpr int FINAL_RIDE = 13;
    constexpr int FANTASTIC_FAIR = 14;
    constexpr int LEVEL_IDX_MAX = 15;
    constexpr int GAME_CLEAR_LEVEL = FINAL_RIDE;
}

namespace LevelKey {
    constexpr uint8_t GEOMETRY = 4;
    constexpr uint8_t EVENT = 6;
    constexpr uint8_t PLAYER = 8;
    constexpr uint8_t SPRITE = 9;
    constexpr uint8_t WATER = 10;
    constexpr uint8_t CANNON = 11;
    constexpr uint8_t TRAMPOLINE = 12;
    constexpr uint8_t EGG = 13;
    constexpr uint8_t FRIEND = 14;
    constexpr uint8_t ENEMY = 15;
    constexpr uint8_t END = 127;
}

namespace KeyCode {
    constexpr int UP = 1;
    constexpr int DOWN = 2;
    constexpr int LEFT = 3;
    constexpr int RIGHT = 4;
    constexpr int SOFTKEY_RIGHT = 5;
    constexpr int SOFTKEY_LEFT = 6;
    constexpr int SOFTKEY_MIDDLE = 7;
    constexpr int NUM0 = 10;
    constexpr int NUM1 = 11;
    constexpr int NUM2 = 12;
    constexpr int NUM3 = 13;
    constexpr int NUM4 = 14;
    constexpr int NUM5 = 15;
    constexpr int NUM6 = 16;
    constexpr int NUM7 = 17;
    constexpr int NUM8 = 18;
    constexpr int NUM9 = 19;
    constexpr int STAR = 20;
    constexpr int POUND = 21;
}

namespace GameScene {
    constexpr int ENTRYPOINT = 0;
    constexpr int LOAD_SAVE_DATA = 1;
    constexpr int INIT = 2;
    constexpr int EXIT_LEVEL = 5;
    constexpr int LOAD_LEVEL = 6;
    constexpr int ENTER_LEVEL = 7;
    constexpr int UNPAUSE_LEVEL = 8;
    constexpr int QUIT_GAME = 9;
    constexpr int MENU_HIGH_SCORES = 10;
    constexpr int START_NEW_GAME = 11;
    constexpr int MENU_TITLE = 17;
    constexpr int MENU_LEVEL_SELECT = 18;
    constexpr int MENU_SOFTLOCK = 19;
    constexpr int MENU_NEW_GAME = 20;
    constexpr int MENU_GUIDE = 22;
    constexpr int CONFIRM_QUIT_GAME = 24;
    constexpr int MENU_PAUSE = 25;
    constexpr int CONFIRM_RESTART_LEVEL = 28;
    constexpr int CONFIRM_RETURN_LEVEL_SELECT = 29;
    constexpr int CONFIRM_EXIT_LEVEL = 30;
    constexpr int INFO_CHAPTER_COMPLETE = 31;
    constexpr int INFO_GAME_BEATEN = 32;
    constexpr int INFO_GAME_COMPLETED = 33;
    constexpr int INFO_FIELD_MESSAGE = 34;
    constexpr int CLOSE_FIELD_MESSAGE = 35;
    constexpr int CALL_TITLE_MENU = 36;
    constexpr int RESTART_LEVEL = 37;
    constexpr int OPEN_MORE_GAMES_URL = 38;
}

namespace EventCommand {
    constexpr int MESSAGE = 0;
    constexpr int OBJ_ANIMATE = 1;
    constexpr int EVENT_TERMINATE = 2;
    constexpr int EVENT_CANCEL = 3;
    constexpr int EVENT_START = 4;
    constexpr int EVENT_PAUSE = 5;
    constexpr int WAIT = 6;
    constexpr int VAR_SET = 7;
    constexpr int VAR_ADD = 8;
    constexpr int VAR_SUB = 9;
    constexpr int VAR_MUL = 10;
    constexpr int VAR_DIV = 11;
    constexpr int BRANCH_IF_NE = 12;
    constexpr int BRANCH_IF_EQ = 13;
    constexpr int BRANCH_IF_GEQ = 14;
    constexpr int BRANCH_IF_LEQ = 15;
    constexpr int OBJ_MOVE = 16;
    constexpr int OBJ_ROTATE = 17;
    constexpr int OBJ_SETPOS = 18;
    constexpr int OBJ_ATTACH = 19;
    constexpr int OBJ_DETACH = 20;
    constexpr int BRANCH = 21;
    constexpr int NOP = 22;
    constexpr int END = 23;
    constexpr int WAIT_ACTOR_GONE = 24;
    constexpr int CHECKPOINT = 25;
    constexpr int PUSH = 26;
    constexpr int GRAVITATE = 27;
    constexpr int ACCELERATE = 28;
    constexpr int OBJ_SET_FLAGS = 29;
    constexpr int CAMERA_TARGET = 30;
    constexpr int CAMERA_SETPARAM = 31;
    constexpr int CAMERA_SETPARAM_DEFAULT = 32;
}

namespace MessageID {
    constexpr int16_t UI_SELECT = 0;
    constexpr int16_t UI_LEAVE = 1;
    constexpr int16_t UI_BACK = 2;
    constexpr int16_t UI_OK = 3;
    constexpr int16_t UI_YES = 4;
    constexpr int16_t UI_NO = 5;
    constexpr int16_t UI_QUIT = 6;
    constexpr int16_t UI_NEW_GAME = 7;
    constexpr int16_t DIALOG_NEW_GAME = 8;
    constexpr int16_t UI_HIGH_SCORES = 9;
    constexpr int16_t UI_GUIDE = 10;
    constexpr int16_t UI_CONTINUE = 11;
    constexpr int16_t EMPTY = 12;
    constexpr int16_t GUIDE_TEXT_1 = 13;
    constexpr int16_t GUIDE_TEXT_2 = 14;
    constexpr int16_t GUIDE_TEXT_3 = 15;
    constexpr int16_t GUIDE_TEXT_4 = 16;
    constexpr int16_t GUIDE_TEXT_5 = 17;
    constexpr int16_t DIALOG_PAUSE_MENU = 18;
    constexpr int16_t DIALOG_QUIT_GAME = 19;
    constexpr int16_t UI_RESTART_LEVEL = 20;
    constexpr int16_t DIALOG_RESTART_LEVEL = 21;
    constexpr int16_t UI_CONTINUE_LEVEL = 22;
    constexpr int16_t UI_RETURN_LEVEL_SELECT = 23;
    constexpr int16_t DIALOG_RETURN_LEVEL_SELECT = 24;
    constexpr int16_t GAME_PROGRESS_WILL_BE_LOST = 25;
    constexpr int16_t LEVEL_PROGRESS_WILL_BE_LOST = 26;
    constexpr int16_t UI_CHAPTERNO_STD = 27;
    constexpr int16_t UI_CHAPTERNO_BONUS = 28;
    constexpr int16_t NEED_COLLECT_COUNT = 29;
    constexpr int16_t BONUS_CHAPTER_UNLOCKED = 30;
    constexpr int16_t LEVEL_MISTY_MORNING = 31;
    constexpr int16_t LEVEL_UNFRIENDLY_FRIENDS = 32;
    constexpr int16_t LEVEL_SEEKING_ANSWERS = 33;
    constexpr int16_t LEVEL_SECRET_STALKWAY = 34;
    constexpr int16_t LEVEL_BUMPY_CRACKS = 35;
    constexpr int16_t LEVEL_INTO_THE_MINES = 36;
    constexpr int16_t LEVEL_A_GLOOMY_PATH = 37;
    constexpr int16_t LEVEL_RUMBLING_SOUNDS = 38;
    constexpr int16_t LEVEL_TUNNEL_OF_TREASURES = 39;
    constexpr int16_t LEVEL_TRAPPED_IN_MACHINE = 40;
    constexpr int16_t LEVEL_WICKED_CIRCUS = 41;
    constexpr int16_t LEVEL_HUNTING_COLOURS = 42;
    constexpr int16_t LEVEL_ALMOST_THERE = 43;
    constexpr int16_t LEVEL_FANTASTIC_FAIR = 44;
    constexpr int16_t LEVEL_FINAL_RIDE = 45;
    constexpr int16_t CHAPTER_COMPLETE = 46;
    constexpr int16_t DIALOG_GAME_BEATEN = 47;
    constexpr int16_t DIALOG_GAME_COMPLETED = 48;
    constexpr int16_t ALL_LEVELS_BEATEN = 49;
    constexpr int16_t ALL_LEVELS_COMPLETED = 50;
    constexpr int16_t TIMER_CHALLENGE = 51;
    constexpr int16_t COLLECTION_CHALLENGE = 52;
    constexpr int16_t NO_MEDALS_WON = 53;
    constexpr int16_t BONUS_CHAPTER_UNLOCKED_DESC = 54;
    constexpr int16_t NEW_FORME_UNLOCKED = 55;
    constexpr int16_t NEW_HIGH_SCORE = 56;
    constexpr int16_t SCORE = 57;
    constexpr int16_t MM_SS = 88;
    constexpr int16_t GAME_TITLE = 89;
    constexpr int16_t IS_TEXT_RIGHT_TO_LEFT_RESERVED = 90;
    constexpr int16_t COUNT = 91;
}

namespace ImageMapParam {
    constexpr int WIDTH = 0;
    constexpr int HEIGHT = 1;
    constexpr int ORIGIN_X = 2;
    constexpr int ORIGIN_Y = 3;
    constexpr int ATLAS_X = 4;
    constexpr int ATLAS_Y = 5;
    constexpr int IMAGE_ID = 6;
}

} // namespace bt
