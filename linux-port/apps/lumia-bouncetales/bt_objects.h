#pragma once
// Nokia Bounce Tales (2008) — Complete 1:1 C++17 port of all 11 GameObject subclasses:
//   GameObject, GeometryObject, SpriteObject, EggObject, TrampolineObject,
//   CannonObject, WaterObject, ParticleObject, EnemyObject, EventObject, BounceObject.

#include "bt_renderer.h"
#include "bt_resources.h"
#include "bt_types.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace bt {

class BounceGame;
class BounceObject;
class EventObject;

// === Base GameObject (GameObject.java) ===
class GameObject {
public:
    static constexpr uint8_t TYPEID_DUMMY = 1;
    static constexpr int32_t FLAG_Z_COORD_MASK = 0x1F;
    static constexpr int32_t FLAG_NOCOLLIDE = 0x20;
    static constexpr int32_t FLAG_NODRAW = 0x80;

    // Global engine camera & render queue state
    static int16_t gameObjInstanceCount;
    static Matrix cameraMatrix;
    static Matrix inverseCameraMatrix;
    static GameObject *cameraTarget;
    static int32_t cameraTimer;
    static int32_t cameraBounceFactor;
    static int32_t cameraStabilizeSpeed;
    static int32_t cameraVelocityX;
    static int32_t cameraVelocityY;

    static Matrix tmpObjMatrix;
    static Matrix screenSpaceMatrix;
    static Matrix rootMatrix;
    static Matrix inverseRootMatrix;
    static int32_t screenAABB[4];
    static int32_t tempBounds[4];

    static std::vector<GameObject*> objectsToRender;
    static int renderObjCount;
    static GameObject *dummyParent;

    // Instance fields
    uint8_t objType = TYPEID_DUMMY;
    int32_t flags = 0;
    int8_t zCoord = 0;

    int16_t objectId = 0;
    int16_t parentIdx = -1;
    int16_t previousIdx = -1;

    GameObject *parentNode = nullptr;
    GameObject *previousNode = nullptr;
    GameObject *nextNode = nullptr;
    GameObject *firstChildNode = nullptr;

    Matrix localObjectMatrix;
    bool objectMatrixIsDirty = true;
    Matrix absoluteObjectMatrix;
    Matrix invAbsoluteObjectMatrix;

    bool renderMatrixIsDirty = true;
    Matrix renderCalcMatrix;
    Matrix inverseRenderCalcMatrix;
    bool geometryTransformIsDirty = true;

    bool bboxIsDirty = true;
    int32_t bboxMinX = 0, bboxMinY = 0, bboxMaxX = 0, bboxMaxY = 0;
    int32_t allBBoxMinX = 0, allBBoxMinY = 0, allBBoxMaxX = 0, allBBoxMaxY = 0;

    GameObject();
    virtual ~GameObject() = default;

    virtual void initialize();
    virtual int readData(const uint8_t *data, int pos);
    virtual void updatePhysics();
    virtual void checkCollisions(GameObject *startNode) { (void)startNode; }
    virtual void onPlayerContact() {}
    virtual void draw(HdRenderer &r, const Matrix &rootMat) { (void)r; (void)rootMat; }

    int16_t getObjectId() const { return objectId; }
    void setObjectId(int16_t id) { objectId = id; }
    uint8_t getObjType() const { return objType; }

    // Exact bit-packed decompression from RLEF level files
    static int decomposeBytesToInts(std::vector<int32_t> &target, int count, int base, const uint8_t *src, int srcPos, int bitsPerInt);
    static int decomposeBytesToShorts(std::vector<int16_t> &target, int count, int base, const uint8_t *src, int srcPos, int bitsPerShort);

    static void allocateRenderPool(int levelObjCount);
    static void setScreenSpaceMatrixByWindow(int winW, int winH);
    static void drawSceneTree(GameObject *root, HdRenderer &r);
    static void updateCamera(bool instant);
    static void snapCameraToTarget();
    static void getWorldMatrix(Matrix &dest);
    static void getScreenWorldAABB(const Matrix &invWorldMatrix, int32_t dest[4]);
    static void makeObjectLinks(std::vector<GameObject*> &objects);

    static bool aabbContainsPoint(int32_t x, int32_t y, int32_t minX, int32_t minY, int32_t maxX, int32_t maxY);
    static bool aabbCheckBoundCross(int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t minX, int32_t minY, int32_t maxX, int32_t maxY);
    static bool aabbIntersects(int32_t minX, int32_t minY, int32_t maxX, int32_t maxY, int32_t cMinX, int32_t cMinY, int32_t cMaxX, int32_t cMaxY);

    bool isInAABB(const int32_t aabb[4]);
    void makeBoundsAbsolute(int32_t dest[4], const Matrix &mat);
    void getBoundsAbs(int32_t dest[4]);

    void setIsDirtyRecursive();
    void recalcAbsObjectMatrix();
    void loadObjectMatrixToTarget(Matrix &dest);

    GameObject *getObjectRoot();
    GameObject *getNextNodeDescendToChildren(GameObject *root);
    GameObject *getNextNode(GameObject *root);
    GameObject *searchByObjId(int16_t searchId);
    bool isChildOf(const GameObject *other) const;
    void makeIndependent();
    void setParent(GameObject *parent);
    void despawn();
    void setBBoxIsDirty();
    void updateBBox();
};

// === Triangulated Vector Terrain (GeometryObject.java) ===
class GeometryObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 2;
    int16_t event = -1;
    uint32_t rgbColor = 0;
    std::vector<int16_t> indexBuffer;
    std::vector<int32_t> xCoordBuffer;
    std::vector<int32_t> yCoordBuffer;
    // Floating-point HD transformed vertices (zero integer rounding jitter!)
    std::vector<float> xbufTransformed;
    std::vector<float> ybufTransformed;

    GeometryObject() { objType = TYPEID; }
    int getVertexCount() const { return static_cast<int>(xCoordBuffer.size()); }
    int readData(const uint8_t *src, int pos) override;
    void initialize() override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
};

// === Level Sprites & Animated Decals (SpriteObject.java) ===
class SpriteObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 5;
    std::vector<int16_t> imageIDs;
    std::vector<int16_t> xCoords;
    std::vector<int16_t> yCoords;
    std::vector<int16_t> actionImageIDs;

    SpriteObject() { objType = TYPEID; }
    int readData(const uint8_t *src, int pos) override;
    void initialize() override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
    void updatePhysics() override;
    void onPlayerContact() override;

private:
    static int getAnmMsPerFrame(int id);
};

// === Collectible Orange Egg (EggObject.java) ===
class EggObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 9;
    EggObject() { objType = TYPEID; }
    void initialize() override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
};

// === Elastic Trampoline Pad (TrampolineObject.java) ===
class TrampolineObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 8;
    int16_t imageId = 0;
    int8_t basePush = 0;
    bool isJumpFinished = false;
    float calcPush = 0.0f;
    int period = 0;
    int progress = 0;
    int animFrame = 0;
    BounceObject *jumper = nullptr;

    TrampolineObject() { objType = TYPEID; }
    int readData(const uint8_t *src, int pos) override;
    void initialize() override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
    void updatePhysics() override;
    void onPlayerContact() override;
    void setJumper(BounceObject *j);
private:
    void releaseJumper();
};

// === Aimable Morphing Cannon (CannonObject.java) ===
class CannonObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 7;
    static constexpr int CANNON_FRAME_LENGTHS[3] = {500, 100, 300};
    static constexpr int CANNON_TOTAL_FRAMES = 900;
    static constexpr int FIRING_FRAME_LENGTH = 300;

    int8_t power = 0;
    bool isFacingRight = false;
    int32_t loadAABBMinX = 0, loadAABBMinY = 0, loadAABBMaxX = 0, loadAABBMaxY = 0;
    int animCountdown = 0;
    int16_t bounceObjId = 0;
    int reloadCooldown = 0;

    CannonObject() { objType = TYPEID; }
    int readData(const uint8_t *src, int pos) override;
    void initialize() override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
    void updatePhysics() override;
    void onPlayerContact() override;
    void rotateUp();
    void rotateDown();
    void fire();
};

// === Dynamic Wavy Water & Air Tunnels (WaterObject.java) ===
class WaterObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 6;
    static constexpr uint32_t COLOR_WATER = 0x441111EEu;
    static constexpr uint32_t COLOR_AIR_TUNNEL = 0x44000000u;
    static constexpr int REGION_SURFACE = 0;
    static constexpr int REGION_DEPTHS = 1;

    uint32_t color = COLOR_WATER;
    int16_t areaMinX = 0, areaMaxX = 0, areaMinY = 0, areaMaxY = 0;
    int8_t gravityXLeft = 0, gravityXRight = 0, gravityYTop = 0, gravityYBottom = 0;
    int8_t region = REGION_SURFACE;
    int vertexCount = 0;
    int maxSplashX = 0;
    int32_t surfaceY = 0;
    int16_t areaWidth = 0;

    int splashTimer = 0;
    std::vector<int8_t> splashYOffsets;
    int splashLimit = 0;
    std::vector<int32_t> splashIntensity;
    std::vector<int32_t> splashSpread;
    std::vector<int8_t> splashDirections;
    std::vector<int8_t> splashPermanence;
    std::vector<int32_t> splashSpeeds;
    std::vector<int32_t> splashXPos;

    int bounceBubbleTimer = 0;
    int ambientParticleTimer = 0;

    WaterObject() { objType = TYPEID; }
    int readData(const uint8_t *src, int pos) override;
    void initialize() override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
    bool isWater() const { return color != COLOR_AIR_TUNNEL; }
    void onBounceSurfaceContact(int32_t xposWeight, float splashIntens, int radius, BounceObject *bounce);
    void updateBounceSwim(int32_t x, int32_t y, BounceObject *bounce);

private:
    void insertSplash(int intensity, int spread, int direction, int speed, int xPos, int permanence);
};

// === Particle Emitter (ParticleObject.java) ===
class ParticleObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 11;
    static constexpr int TYPE_SPRITE_4DIR = 0;
    static constexpr int TYPE_BUBBLES = 1;
    static constexpr int TYPE_SPRITE_RANDOM = 2;
    static constexpr int TYPE_SPRITE_BY_PARTICLE_NO = 3;
    static constexpr int TYPE_SHOWER = 4;
    static constexpr int TYPE_COLLAPSE = 5;
    static constexpr int TYPE_TRAIL = 6;
    static constexpr int TYPE_SPRITE_2DIR = 7;

    std::vector<int> imageIDs;
    int type = 0;
    int accelX = 0, accelY = 0;
    int ambientVelocityX = 0, ambientVelocityY = 0;
    int falloff = 0;
    int animationLifespan = 1000;
    int maxParticleCount = 0;

    int particleCount = -1;
    std::vector<int32_t> particleLifespans;
    std::vector<int32_t> particlePositionsX;
    std::vector<int32_t> particlePositionsY;
    std::vector<int32_t> velocityX;
    std::vector<int32_t> velocityY;
    std::vector<int8_t> particleImageIndices;
    std::vector<int8_t> showerDir;
    std::vector<int16_t> showerTimer;

    int32_t bubblePopY = 0;
    int32_t maxVelocityY = 0;

    ParticleObject(int maxParticles, int ax, int ay, int ambX, int ambY, int fo, int tp,
                   const std::vector<int> &sprites, int animLife, int zc);
    void draw(HdRenderer &r, const Matrix &rootMat) override;
    void attachToObject(GameObject *obj);
    void emitCircle(int count, int32_t posX, int32_t posY, int dirScaleX, int dirScaleY, int lifeBase, int lifeRange);
    void emitBlast(int count, int32_t posX, int32_t posY, int scaleBase, int scaleRange,
                   int32_t dirX, int32_t dirY, int dirBias, int lifeBase, int lifeRange);
    void emitBurst(int count, int32_t posX, int32_t posY, int dispBase, int dispRange,
                   int dirAngleBase, int dirAngleRange, int lifeBase, int lifeRange);
    void emitIndependentBursts(int count, int32_t xMin, int32_t yMin, int32_t xMax, int32_t yMax,
                               int dispBase, int dispRange, int dirAngleBase, int dirAngleRange, int lifeBase, int lifeRange);
    void emitTrail(int count, int32_t posX, int32_t posY, int32_t dim, int dispBase, int dispRange,
                   int dirAngleBase, int dirAngleRange, int lifeBase, int lifeRange);

private:
    static void rotatePoint(int angleDeg, int32_t x, int32_t y, int32_t &outX, int32_t &outY);
};

// === Enemies: Candle & Hypnotised Mole (EnemyObject.java) ===
class EnemyObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 10;
    static constexpr int TYPE_CANDLE = 0;
    static constexpr int TYPE_BUMPER_UNUSED = 1;
    static constexpr int TYPE_MOLE = 2;
    static constexpr int TYPE_STALKER_UNUSED = 3;

    int8_t enemyType = 0;
    int32_t movePoint1X = 0, movePoint1Y = 0, movePoint2X = 0, movePoint2Y = 0;
    int8_t state = 1;
    int8_t propelType = 1;
    int8_t curMovePoint = 0;
    bool facingLeft = false;
    int rechargeTimer = 0;
    int moleWaitTimer = 2000;
    int molePeekPeriod = 800;
    int molePeekTimer = 0;
    bool moleIsVulnerable = false;
    int32_t stalkerInitX = 0, stalkerInitY = 0;

    EnemyObject() { objType = TYPEID; }
    int readData(const uint8_t *src, int pos) override;
    void initialize() override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
    void updatePhysics() override;
    void onPlayerContact() override;
    void onPlayerHit();
    void stomp();

private:
    void killAndDropEgg();
    static void bounceAwayPlayerOnStomp();
};

// === Event / Cutscene / Trigger Bytecode VM (EventObject.java) ===
class EventObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 3;
    static constexpr int8_t STATE_WAITING = 0;
    static constexpr int8_t STATE_TERMINATED = 1;
    static constexpr int8_t STATE_ACTIVE = 2;
    static constexpr int8_t STATE_PAUSED = 3;

    static int32_t eventVars[72];
    static int readPtr;
    static std::vector<EventObject*> *currentEventsPtr;

    std::vector<std::vector<uint8_t>> events;
    int8_t eventCount = 0;
    int8_t triggerByLeave = 0;
    int16_t triggerObjId = -1;
    int8_t repeatable = 0;

    GameObject *actorsInAreaQueue[2] = {nullptr, nullptr};
    int queuedAreaActorCount = 0;
    GameObject *lastActorsInArea[2] = {nullptr, nullptr};
    int lastAreaActorCount = 0;

    int8_t eventState = STATE_WAITING;
    int8_t currentEvent = -1;

    EventObject() { objType = TYPEID; }
    int readData(const uint8_t *src, int pos) override;
    void changeEventState(int newState);

    static void updateEvents(std::vector<EventObject*> &evList);
    static void checkBounceEventTrigger(std::vector<EventObject*> &evList, BounceObject *bounce);

private:
    static float getFloatEventVar(uint8_t idx);
    static void setFloatEventVar(uint8_t idx, float v);
    static float readFloat(const uint8_t *arr, int offset);
    static int32_t readInteger(const uint8_t *arr, int offset);
    bool executeEvent(std::vector<uint8_t> &evCmd);
    void resetTransformEvents();
    static bool arrayContains(GameObject * const arr[2], int count, GameObject *obj);
};

// === Player & Friend Ball: 3 Forms, Squash/Stretch, Eyes, Full Physics (BounceObject.java) ===
class BounceObject final : public GameObject {
public:
    static constexpr uint8_t TYPEID = 4;
    static constexpr int FORME_BOUNCE = 0;
    static constexpr int FORME_BUMPY_CRACKS = 1;
    static constexpr int FORME_WOLLY = 2;
    static constexpr int MAX_COLLISION_POINTS = 16;

    static constexpr int BALL_DIMENS[3] = {20, 20, 20};
    static int BALL_DIMENS_SCREENSPACE[3];
    static constexpr float GRAVITY[3] = {1.0f, 1.4f, 0.5f};

    bool isPlayer = false;
    int idleAnimStartTimer = 3000;
    int eyeFrame = 0;
    int idleAnimTimer = 0;

    bool isVisible = true;
    uint32_t fadeColor = 0;

    bool enablePhysics = true;
    bool isGrounded = false;
    float airTimeCounter = 0.0f;

    float curXVelocity = 0.0f, curYVelocity = 0.0f, curVelocity = 0.0f;
    float lastXVelocity = 0.0f, lastYVelocity = 0.0f;
    float slopeSinAbs = 0.0f, slopeCosAbs = 1.0f;
    float torqueFalloff = 0.5f;
    float torqueX = 0.0f, torqueY = 0.0f;
    float rotation = 0.0f;
    float gravityX = 0.0f, gravityY = 0.0f;
    float pushX = 0.0f, pushY = 0.0f;
    int ballForme = FORME_BOUNCE;

    bool reqSkipAccelStretch = false;
    int32_t reqStretchMagnitudes[4] = {};
    int32_t stretchMagnitudes[4] = {};
    int32_t stretchResults[4] = {};
    int32_t stretchResultsAbs[4] = {};
    int32_t stretchDirBalance[4] = {};
    int32_t stretchBuffer[4] = {};

    int collPointCount = 0;
    bool collIsPenetrating[MAX_COLLISION_POINTS] = {};
    int32_t collPointsX[MAX_COLLISION_POINTS] = {};
    int32_t collPointsY[MAX_COLLISION_POINTS] = {};
    int32_t collNormX[MAX_COLLISION_POINTS] = {};
    int32_t collNormY[MAX_COLLISION_POINTS] = {};
    int32_t collGeomMoveX[MAX_COLLISION_POINTS] = {};
    int32_t collGeomMoveY[MAX_COLLISION_POINTS] = {};

    int superBounceParticleTimer = 0;

    explicit BounceObject(bool player);
    static void updateScreenSpaceConstants();

    void initialize() override;
    void setPosXY(int32_t posX, int32_t posY);
    void checkCollisions(GameObject *startNode) override;
    void draw(HdRenderer &r, const Matrix &rootMat) override;
    void updatePhysics() override;

    void resetPhysics();
    void updateDeathAnimation();
    void jump(bool small);
    void moveLeft();
    void moveRight();
    void cycleForme();

private:
    static bool aabbRayResult;
    static int32_t aabbRayX, aabbRayY, aabbRayWeight;

    void registCollPoint(GeometryObject *geom, int32_t t, int32_t x, int32_t y, int32_t nx, int32_t ny, bool z);
    static bool aabbIntersectRay(int32_t minX, int32_t minY, int32_t width, int32_t height,
                                 int32_t rayx1, int32_t rayy1, int32_t rayx2, int32_t rayy2, int32_t epsilon);
    static bool intersectCircleVertex(int32_t x, int32_t y, int32_t dxNorm, int32_t dyNorm,
                                      int32_t dist, int32_t vx, int32_t vy, int32_t radius);
    void stretchInDirection(int dir, int32_t magnitude);
    void resetStretch();
    void fillStretchedCircle(float cx, float cy, float radius, float stretchRadius, uint32_t color,
                             HdRenderer &r, bool writeStretchBuffer, bool plusOneW);
};

} // namespace bt
