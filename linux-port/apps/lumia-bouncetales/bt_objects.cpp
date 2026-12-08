#include "bt_objects.h"
#include "bt_game.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>

namespace bt {

// === Static definitions ===
Matrix Matrix::temp;
int32_t Matrix::vectorMulRslX = 0;
int32_t Matrix::vectorMulRslY = 0;

int16_t GameObject::gameObjInstanceCount = 0;
Matrix GameObject::cameraMatrix;
Matrix GameObject::inverseCameraMatrix;
GameObject *GameObject::cameraTarget = nullptr;
int32_t GameObject::cameraTimer = 0;
int32_t GameObject::cameraBounceFactor = 90;
int32_t GameObject::cameraStabilizeSpeed = 140;
int32_t GameObject::cameraVelocityX = 0;
int32_t GameObject::cameraVelocityY = 0;
Matrix GameObject::tmpObjMatrix;
Matrix GameObject::screenSpaceMatrix;
Matrix GameObject::rootMatrix;
Matrix GameObject::inverseRootMatrix;
int32_t GameObject::screenAABB[4] = {};
int32_t GameObject::tempBounds[4] = {};
std::vector<GameObject*> GameObject::objectsToRender;
int GameObject::renderObjCount = 0;
GameObject *GameObject::dummyParent = nullptr;

int32_t EventObject::eventVars[72] = {};
int EventObject::readPtr = 0;
std::vector<EventObject*> *EventObject::currentEventsPtr = nullptr;

int BounceObject::BALL_DIMENS_SCREENSPACE[3] = {14, 14, 14};
bool BounceObject::aabbRayResult = false;
int32_t BounceObject::aabbRayX = 0;
int32_t BounceObject::aabbRayY = 0;
int32_t BounceObject::aabbRayWeight = 0;

// ============================================================================
// GameObject
// ============================================================================

GameObject::GameObject() {
    objectId = gameObjInstanceCount++;
}

void GameObject::initialize() {
    bboxMinX = INT32_MAX;
    bboxMinY = INT32_MAX;
    bboxMaxX = INT32_MIN;
    bboxMaxY = INT32_MIN;
}

int GameObject::readData(const uint8_t *b, int pos) {
    parentIdx = readI16(b, pos); pos += 2;
    previousIdx = readI16(b, pos); pos += 2;
    uint8_t transformFlags = b[pos++];
    if ((transformFlags & 7) == 7) {
        localObjectMatrix.m00 = readI32(b, pos); pos += 4;
        localObjectMatrix.m01 = readI32(b, pos); pos += 4;
        localObjectMatrix.translationX = readI32(b, pos); pos += 4;
        localObjectMatrix.m10 = readI32(b, pos); pos += 4;
        localObjectMatrix.m11 = readI32(b, pos); pos += 4;
        localObjectMatrix.translationY = readI32(b, pos); pos += 4;
    } else {
        if ((transformFlags & 1) > 0) {
            localObjectMatrix.translationX = LP32::fromInt(readI16(b, pos)); pos += 2;
            localObjectMatrix.translationY = LP32::fromInt(readI16(b, pos)); pos += 2;
        }
        if ((transformFlags & 2) > 0) {
            localObjectMatrix.setRotation(LP32::toFloat(readI32(b, pos))); pos += 4;
        }
        if ((transformFlags & 4) > 0) {
            localObjectMatrix.setScale(readI32(b, pos), readI32(b, pos + 4)); pos += 8;
        }
    }
    flags = readI32(b, pos); pos += 4;
    zCoord = static_cast<int8_t>((flags & FLAG_Z_COORD_MASK) - 16);
    renderCalcMatrix.setFromMatrix(localObjectMatrix);
    return pos;
}

int GameObject::decomposeBytesToInts(std::vector<int32_t> &target, int count, int base,
                                     const uint8_t *src, int srcPos, int bitsPerInt) {
    uint64_t bitBuffer = 0;
    int bufIdx = 0;
    int index = 0;
    uint32_t signBit = 1u << (bitsPerInt - 1);
    uint32_t mask = (bitsPerInt >= 32) ? 0xFFFFFFFFu : ((1u << bitsPerInt) - 1u);
    while (index < count) {
        bitBuffer |= (uint64_t(src[srcPos++]) << bufIdx);
        bufIdx += 8;
        bitBuffer &= ((1ULL << bufIdx) - 1ULL);
        while (bitsPerInt <= bufIdx) {
            uint32_t masked = static_cast<uint32_t>(bitBuffer & mask);
            int32_t val = static_cast<int32_t>(masked);
            if ((masked & signBit) != 0) {
                val = static_cast<int32_t>(masked | ~mask);
            }
            if (index < count) {
                target[index++] = LP32::fromInt(val + base);
            }
            bufIdx -= bitsPerInt;
            bitBuffer >>= bitsPerInt;
        }
    }
    return srcPos;
}

int GameObject::decomposeBytesToShorts(std::vector<int16_t> &target, int count, int base,
                                       const uint8_t *src, int srcPos, int bitsPerShort) {
    uint64_t bitBuffer = 0;
    int bufIdx = 0;
    int index = 0;
    uint32_t signBit = 1u << (bitsPerShort - 1);
    uint32_t mask = (bitsPerShort >= 32) ? 0xFFFFFFFFu : ((1u << bitsPerShort) - 1u);
    while (index < count) {
        bitBuffer |= (uint64_t(src[srcPos++]) << bufIdx);
        bufIdx += 8;
        bitBuffer &= ((1ULL << bufIdx) - 1ULL);
        while (bitsPerShort <= bufIdx) {
            uint32_t masked = static_cast<uint32_t>(bitBuffer & mask);
            int32_t val = static_cast<int32_t>(masked);
            if ((masked & signBit) != 0) {
                val = static_cast<int32_t>(masked | ~mask);
            }
            if (index < count) {
                target[index++] = static_cast<int16_t>(val + base);
            }
            bufIdx -= bitsPerShort;
            bitBuffer >>= bitsPerShort;
        }
    }
    return srcPos;
}

void GameObject::updatePhysics() {
    if (renderMatrixIsDirty) {
        if (parentNode != nullptr) {
            Matrix::multMatrices(parentNode->renderCalcMatrix, localObjectMatrix, renderCalcMatrix);
        } else {
            renderCalcMatrix.setFromMatrix(localObjectMatrix);
        }
        renderCalcMatrix.invert(inverseRenderCalcMatrix);
        renderMatrixIsDirty = false;
    }
}

void GameObject::allocateRenderPool(int levelObjCount) {
    objectsToRender.assign(std::max(64, levelObjCount + 32), nullptr);
    renderObjCount = 0;
}

void GameObject::setScreenSpaceMatrixByWindow(int winW, int winH) {
    screenSpaceMatrix.m00 = 43266;
    screenSpaceMatrix.m01 = 0;
    screenSpaceMatrix.m10 = 0;
    screenSpaceMatrix.m11 = -43266;
    if (winW < 200) {
        screenSpaceMatrix.m00 = 22306;
        screenSpaceMatrix.m11 = -22306;
    }
    screenSpaceMatrix.translationX = LP32::fromInt(winW) >> 1;
    screenSpaceMatrix.translationY = LP32::fromInt(winH) >> 1;
}

void GameObject::drawSceneTree(GameObject *root, HdRenderer &r) {
    if (!root) return;
    getWorldMatrix(rootMatrix);
    rootMatrix.invert(inverseRootMatrix);
    getScreenWorldAABB(inverseRootMatrix, screenAABB);
    renderObjCount = 0;
    GameObject *cur = root;
    while (cur != nullptr) {
        if (cur->objType != ParticleObject::TYPEID && !cur->isInAABB(screenAABB)) {
            cur = cur->getNextNode(root);
        } else if ((cur->flags & FLAG_NODRAW) != 0) {
            cur = cur->getNextNodeDescendToChildren(root);
        } else {
            if (renderObjCount >= static_cast<int>(objectsToRender.size())) {
                objectsToRender.resize(objectsToRender.size() + 64, nullptr);
            }
            objectsToRender[renderObjCount++] = cur;
            cur = cur->getNextNodeDescendToChildren(root);
        }
    }
    if (renderObjCount > 1) {
        // Stable descending sort by zCoord (higher zCoord drawn first -> background to foreground!)
        std::stable_sort(objectsToRender.begin(), objectsToRender.begin() + renderObjCount,
                         [](const GameObject *a, const GameObject *b) {
                             return a->zCoord > b->zCoord;
                         });
    }
    for (int i = 0; i < renderObjCount; ++i) {
        objectsToRender[i]->draw(r, rootMatrix);
    }
    renderObjCount = 0;
}

void GameObject::updateCamera(bool instant) {
    if (!cameraTarget) return;
    int delta = gGame->updateDelta;
    cameraTarget->loadObjectMatrixToTarget(tmpObjMatrix);
    int32_t vx = 0, vy = 0;
    if (delta != 0) {
        vx = (tmpObjMatrix.translationX - cameraTarget->renderCalcMatrix.translationX) / delta;
        vy = (tmpObjMatrix.translationY - cameraTarget->renderCalcMatrix.translationY) / delta;
    }
    int32_t i5 = vx << 7;
    int32_t i6 = (-vy) << 7;
    int32_t i7 = tmpObjMatrix.translationX;
    int32_t i8 = tmpObjMatrix.translationY;
    screenSpaceMatrix.invert(Matrix::temp);
    Matrix::temp.mulDirection(0, LP32::fromInt((-gGame->currentHeight) / 5));
    int32_t i9 = Matrix::vectorMulRslX;
    int32_t i10 = Matrix::vectorMulRslY;
    Matrix::temp.mulDirection(i5, i6);
    int32_t cameraTx = Matrix::vectorMulRslX + i5 + i7 + i9;
    int32_t cameraTy = Matrix::vectorMulRslY + i6 + i8 + i10;
    if (instant) {
        cameraMatrix.translationX = cameraTx;
        cameraMatrix.translationY = cameraTy;
    } else {
        int32_t i13 = cameraTx - cameraMatrix.translationX;
        int32_t i14 = cameraTy - cameraMatrix.translationY;
        int32_t i3 = 0;
        if (std::abs(i13) < 327680) i13 = 0;
        if (std::abs(i14) >= 327680) i3 = i14;
        cameraTimer += delta;
        while (cameraTimer >= 15) {
            cameraMatrix.translationX += cameraVelocityX * 15;
            cameraMatrix.translationY += cameraVelocityY * 15;
            cameraVelocityX += static_cast<int32_t>((int64_t(cameraBounceFactor) * 15 * (i13 >> 6)) >> 14);
            cameraVelocityY += static_cast<int32_t>((int64_t(cameraBounceFactor) * 15 * (i3 >> 6)) >> 14);
            cameraVelocityX -= static_cast<int32_t>((int64_t(cameraStabilizeSpeed) * 15 * cameraVelocityX) >> 14);
            cameraVelocityY -= static_cast<int32_t>((int64_t(cameraStabilizeSpeed) * 15 * cameraVelocityY) >> 14);
            cameraTimer -= 15;
        }
    }
}

void GameObject::snapCameraToTarget() {
    cameraVelocityX = 0;
    cameraVelocityY = 0;
    updateCamera(true);
}

bool GameObject::isInAABB(const int32_t aabb[4]) {
    getBoundsAbs(tempBounds);
    return aabbIntersects(tempBounds[0], tempBounds[1], tempBounds[2], tempBounds[3],
                          aabb[0], aabb[1], aabb[2], aabb[3]);
}

void GameObject::getWorldMatrix(Matrix &dest) {
    cameraMatrix.invert(inverseCameraMatrix);
    Matrix::multMatrices(screenSpaceMatrix, inverseCameraMatrix, dest);
    // Keep sub-pixel fractional precision in dest.translationX/Y for buttery smooth 1280x768 HD scrolling!
}

void GameObject::getScreenWorldAABB(const Matrix &invWorldMatrix, int32_t dest[4]) {
    invWorldMatrix.mulVector(0, 0);
    int32_t x0 = Matrix::vectorMulRslX;
    int32_t y0 = Matrix::vectorMulRslY;
    invWorldMatrix.mulVector(LP32::fromInt(gGame->currentWidth), LP32::fromInt(gGame->currentHeight));
    int32_t x1 = Matrix::vectorMulRslX;
    int32_t y1 = Matrix::vectorMulRslY;
    dest[0] = std::min(x0, x1);
    dest[1] = std::min(y0, y1);
    dest[2] = std::max(x0, x1);
    dest[3] = std::max(y0, y1);
}

void GameObject::makeBoundsAbsolute(int32_t dest[4], const Matrix &mat) {
    tmpObjMatrix.setFromMatrix(mat);
    int32_t xs[4] = {dest[0], dest[0], dest[2], dest[2]};
    int32_t ys[4] = {dest[1], dest[3], dest[3], dest[1]};
    int32_t minX = INT32_MAX, minY = INT32_MAX, maxX = INT32_MIN, maxY = INT32_MIN;
    for (int i = 0; i < 4; ++i) {
        tmpObjMatrix.mulVector(xs[i], ys[i]);
        minX = std::min(minX, Matrix::vectorMulRslX);
        minY = std::min(minY, Matrix::vectorMulRslY);
        maxX = std::max(maxX, Matrix::vectorMulRslX);
        maxY = std::max(maxY, Matrix::vectorMulRslY);
    }
    dest[0] = minX; dest[1] = minY; dest[2] = maxX; dest[3] = maxY;
}

void GameObject::getBoundsAbs(int32_t dest[4]) {
    dest[0] = allBBoxMinX; dest[1] = allBBoxMinY;
    dest[2] = allBBoxMaxX; dest[3] = allBBoxMaxY;
    loadObjectMatrixToTarget(tmpObjMatrix);
    makeBoundsAbsolute(dest, tmpObjMatrix);
}

bool GameObject::aabbContainsPoint(int32_t x, int32_t y, int32_t minX, int32_t minY, int32_t maxX, int32_t maxY) {
    return x >= minX && x <= maxX && y >= minY && y <= maxY;
}

bool GameObject::aabbCheckBoundCross(int32_t i, int32_t i2, int32_t i3, int32_t i4,
                                     int32_t minX, int32_t minY, int32_t maxX, int32_t maxY) {
    int64_t dimX = int64_t(maxX) - minX;
    int64_t dimY = int64_t(maxY) - minY;
    int64_t dimX2 = int64_t(i3) - i;
    int64_t dimY2 = int64_t(i4) - i2;
    int64_t j5 = int64_t(i) + i3 - minX - maxX;
    int64_t j6 = int64_t(i2) + i4 - minY - maxY;
    int64_t dimX2Abs = dimX2 > 0 ? dimX2 : -dimX2;
    if ((j5 > 0 ? j5 : -j5) > dimX + dimX2Abs) return false;
    int64_t dimY2Abs = dimY2 > 0 ? dimY2 : -dimY2;
    if ((j6 > 0 ? j6 : -j6) > dimY + dimY2Abs) return false;
    int64_t j9 = (j5 * dimY2) - (j6 * dimX2);
    if (j9 <= 0) j9 = -j9;
    return j9 <= (dimX * dimY2Abs) + (dimY * dimX2Abs);
}

bool GameObject::aabbIntersects(int32_t minX, int32_t minY, int32_t maxX, int32_t maxY,
                                int32_t cMinX, int32_t cMinY, int32_t cMaxX, int32_t cMaxY) {
    return maxX >= cMinX && minX <= cMaxX && maxY >= cMinY && minY <= cMaxY;
}

void GameObject::setIsDirtyRecursive() {
    GameObject *obj = this;
    while (obj != nullptr) {
        obj->renderMatrixIsDirty = true;
        obj->objectMatrixIsDirty = true;
        obj->geometryTransformIsDirty = true;
        obj = obj->getNextNodeDescendToChildren(this);
    }
}

void GameObject::recalcAbsObjectMatrix() {
    absoluteObjectMatrix.setFromMatrix(localObjectMatrix);
    for (GameObject *p = parentNode; p != nullptr; p = p->parentNode) {
        Matrix::multMatrices(p->localObjectMatrix, absoluteObjectMatrix, absoluteObjectMatrix);
    }
    absoluteObjectMatrix.invert(invAbsoluteObjectMatrix);
    objectMatrixIsDirty = false;
}

void GameObject::loadObjectMatrixToTarget(Matrix &dest) {
    if (objectMatrixIsDirty) recalcAbsObjectMatrix();
    dest.setFromMatrix(absoluteObjectMatrix);
}

void GameObject::makeObjectLinks(std::vector<GameObject*> &objects) {
    for (size_t i = 0; i < objects.size(); ++i) {
        GameObject *obj = objects[i];
        if (!obj) continue;
        if (obj->parentIdx > -1 && obj->parentIdx < static_cast<int>(objects.size())) {
            GameObject *p = objects[obj->parentIdx];
            obj->parentNode = p;
            if (p && p->firstChildNode == nullptr) {
                p->firstChildNode = obj;
            }
        }
        if (obj->previousIdx > -1 && obj->previousIdx < static_cast<int>(objects.size())) {
            GameObject *prev = objects[obj->previousIdx];
            obj->previousNode = prev;
            if (prev) prev->nextNode = obj;
        }
    }
    for (GameObject *obj : objects) {
        if (!obj) continue;
        obj->renderMatrixIsDirty = true;
        obj->bboxIsDirty = true;
        obj->objectMatrixIsDirty = true;
        obj->recalcAbsObjectMatrix();
        obj->loadObjectMatrixToTarget(tmpObjMatrix);
        obj->renderCalcMatrix.setFromMatrix(tmpObjMatrix);
        obj->renderCalcMatrix.invert(obj->inverseRenderCalcMatrix);
    }
}

GameObject *GameObject::getObjectRoot() {
    GameObject *r = this;
    while (r->parentNode != nullptr) r = r->parentNode;
    return r;
}

GameObject *GameObject::getNextNodeDescendToChildren(GameObject *root) {
    if (!root) return nullptr;
    if (firstChildNode) return firstChildNode;
    if (this == root) return nullptr;
    if (nextNode) return nextNode;
    GameObject *p = parentNode;
    while (p != nullptr && p != root) {
        if (p->nextNode) return p->nextNode;
        p = p->parentNode;
    }
    return nullptr;
}

GameObject *GameObject::getNextNode(GameObject *root) {
    if (!root || this == root) return nullptr;
    if (nextNode) return nextNode;
    GameObject *p = parentNode;
    while (p != nullptr && p != root) {
        if (p->nextNode) return p->nextNode;
        p = p->parentNode;
    }
    return nullptr;
}

GameObject *GameObject::searchByObjId(int16_t searchId) {
    GameObject *res = this;
    while (res != nullptr && res->objectId != searchId) {
        res = res->getNextNodeDescendToChildren(this);
    }
    return res;
}

bool GameObject::isChildOf(const GameObject *other) const {
    for (const GameObject *p = parentNode; p != nullptr; p = p->parentNode) {
        if (p == other) return true;
    }
    return false;
}

void GameObject::makeIndependent() {
    GameObject *root = getObjectRoot();
    if (parentNode != nullptr && parentNode != root) {
        loadObjectMatrixToTarget(tmpObjMatrix);
        localObjectMatrix.setFromMatrix(tmpObjMatrix);
        setParent(root);
    }
}

void GameObject::setParent(GameObject *parent) {
    if (!parent || parent == this || parent->isChildOf(this)) return;
    despawn();
    nextNode = parent->firstChildNode;
    if (nextNode) nextNode->previousNode = this;
    parentNode = parent;
    parentNode->firstChildNode = this;
}

void GameObject::despawn() {
    if (parentNode != nullptr) {
        if (parentNode->firstChildNode == this) {
            parentNode->firstChildNode = nextNode;
            if (nextNode) nextNode->previousNode = nullptr;
        } else {
            if (previousNode) previousNode->nextNode = nextNode;
            if (nextNode) nextNode->previousNode = previousNode;
        }
        parentNode = nullptr;
        nextNode = nullptr;
        previousNode = nullptr;
    }
}

void GameObject::setBBoxIsDirty() {
    for (GameObject *obj = this; obj != nullptr; obj = obj->parentNode) {
        obj->bboxIsDirty = true;
    }
}

void GameObject::updateBBox() {
    if (!bboxIsDirty) return;
    allBBoxMinX = bboxMinX;
    allBBoxMinY = bboxMinY;
    allBBoxMaxX = bboxMaxX;
    allBBoxMaxY = bboxMaxY;
    for (GameObject *obj = firstChildNode; obj != nullptr; obj = obj->nextNode) {
        obj->updateBBox();
        int32_t cxs[4] = {obj->allBBoxMinX, obj->allBBoxMinX, obj->allBBoxMaxX, obj->allBBoxMaxX};
        int32_t cys[4] = {obj->allBBoxMinY, obj->allBBoxMaxY, obj->allBBoxMaxY, obj->allBBoxMinY};
        for (int i = 0; i < 4; ++i) {
            obj->localObjectMatrix.mulVector(cxs[i], cys[i]);
            allBBoxMinX = std::min(allBBoxMinX, Matrix::vectorMulRslX);
            allBBoxMinY = std::min(allBBoxMinY, Matrix::vectorMulRslY);
            allBBoxMaxX = std::max(allBBoxMaxX, Matrix::vectorMulRslX);
            allBBoxMaxY = std::max(allBBoxMaxY, Matrix::vectorMulRslY);
        }
    }
    bboxIsDirty = false;
}

// ============================================================================
// GeometryObject (Native Floating-Point HD Vector Terrain!)
// ============================================================================

int GeometryObject::readData(const uint8_t *src, int pos) {
    pos = GameObject::readData(src, pos);
    int vertexCount = readI16(src, pos) + 1;
    int facepointCount = readI16(src, pos + 2);
    rgbColor = static_cast<uint32_t>(readI32(src, pos + 4));
    xCoordBuffer.assign(vertexCount, 0);
    yCoordBuffer.assign(vertexCount, 0);
    xbufTransformed.assign(vertexCount, 0.0f);
    ybufTransformed.assign(vertexCount, 0.0f);
    indexBuffer.assign(facepointCount, 0);
    int dataBitSize = static_cast<int8_t>(src[pos + 8]);
    int16_t vxBase = readI16(src, pos + 9);
    pos = decomposeBytesToInts(xCoordBuffer, vertexCount - 1, vxBase, src, pos + 11, dataBitSize);
    int16_t vyBase = readI16(src, pos);
    pos = decomposeBytesToInts(yCoordBuffer, vertexCount - 1, vyBase, src, pos + 2, dataBitSize);
    int idxBitSize = static_cast<int8_t>(src[pos]);
    pos = decomposeBytesToShorts(indexBuffer, facepointCount, 0, src, pos + 1, idxBitSize);
    xCoordBuffer[vertexCount - 1] = xCoordBuffer[0];
    yCoordBuffer[vertexCount - 1] = yCoordBuffer[0];
    event = readI16(src, pos);
    pos += 2;
    initialize();
    return pos;
}

void GeometryObject::initialize() {
    GameObject::initialize();
    for (size_t i = 0; i < xCoordBuffer.size(); ++i) {
        bboxMinX = std::min(bboxMinX, xCoordBuffer[i]);
        bboxMaxX = std::max(bboxMaxX, xCoordBuffer[i]);
        bboxMinY = std::min(bboxMinY, yCoordBuffer[i]);
        bboxMaxY = std::max(bboxMaxY, yCoordBuffer[i]);
    }
}

void GeometryObject::draw(HdRenderer &r, const Matrix &rootMat) {
    if (geometryTransformIsDirty) {
        loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
        Matrix rNoTrans = rootMat;
        rNoTrans.translationX = 0;
        rNoTrans.translationY = 0;
        Matrix::multMatrices(rNoTrans, GameObject::tmpObjMatrix, Matrix::temp);
        for (size_t i = 0; i < xCoordBuffer.size(); ++i) {
            Matrix::temp.mulVector(xCoordBuffer[i], yCoordBuffer[i]);
            xbufTransformed[i] = LP32::toFloat(Matrix::vectorMulRslX);
            ybufTransformed[i] = LP32::toFloat(Matrix::vectorMulRslY);
        }
        geometryTransformIsDirty = false;
    }

    float maxX = float(gGame->currentWidth);
    float maxY = float(gGame->currentHeight);
    float tx = LP32::toFloat(rootMat.translationX);
    float ty = LP32::toFloat(rootMat.translationY);

    r.setColor(0xFF000000u | (gGame->getStolenColorIfApplicable(rgbColor) & 0x00FFFFFFu));
    for (size_t f = 0; f + 2 < indexBuffer.size(); f += 3) {
        int v1 = indexBuffer[f], v2 = indexBuffer[f + 1], v3 = indexBuffer[f + 2];
        float x1 = xbufTransformed[v1] + tx, y1 = ybufTransformed[v1] + ty;
        float x2 = xbufTransformed[v2] + tx, y2 = ybufTransformed[v2] + ty;
        float x3 = xbufTransformed[v3] + tx, y3 = ybufTransformed[v3] + ty;
        if ((x1 >= 0 || x2 >= 0 || x3 >= 0) && (y1 >= 0 || y2 >= 0 || y3 >= 0) &&
            (x1 <= maxX || x2 <= maxX || x3 <= maxX) && (y1 <= maxY || y2 <= maxY || y3 <= maxY)) {
            r.fillTriangle(x1, y1, x2, y2, x3, y3);
        }
    }
}

// ============================================================================
// SpriteObject
// ============================================================================

int SpriteObject::readData(const uint8_t *b, int pos) {
    pos = GameObject::readData(b, pos);
    int count = b[pos++] & 0xFF;
    xCoords.assign(count, 0);
    yCoords.assign(count, 0);
    imageIDs.assign(count, 0);
    actionImageIDs.assign(count, -1);
    if (count > 0) {
        int bitSize = b[pos++] & 0xFF;
        int16_t baseX = readI16(b, pos); pos += 2;
        int16_t baseY = readI16(b, pos); pos += 2;
        if (bitSize > 0) {
            pos = decomposeBytesToShorts(xCoords, count, baseX, b, pos, bitSize);
            pos = decomposeBytesToShorts(yCoords, count, baseY, b, pos, bitSize);
        } else {
            for (int i = 0; i < count; ++i) {
                xCoords[i] = baseX;
                yCoords[i] = baseY;
            }
        }
        pos = decomposeBytesToShorts(imageIDs, count, 0, b, pos, 16);
    }
    return pos;
}

void SpriteObject::initialize() {
    GameObject::initialize();
    for (size_t i = 0; i < imageIDs.size(); ++i) {
        int w  = (gGame->res.getImageMapParam(imageIDs[i], ImageMapParam::WIDTH) << 16) / GameObject::screenSpaceMatrix.m00;
        int h  = (gGame->res.getImageMapParam(imageIDs[i], ImageMapParam::HEIGHT) << 16) / GameObject::screenSpaceMatrix.m00;
        int ox = (gGame->res.getImageMapParam(imageIDs[i], ImageMapParam::ORIGIN_X) << 16) / GameObject::screenSpaceMatrix.m00;
        int oy = (gGame->res.getImageMapParam(imageIDs[i], ImageMapParam::ORIGIN_Y) << 16) / GameObject::screenSpaceMatrix.m00;
        int x = xCoords[i] - ox;
        int endX = x + w;
        int y = yCoords[i] - (h - oy);
        int endY = y + h;
        bboxMinX = std::min(bboxMinX, x);
        bboxMaxX = std::max(bboxMaxX, endX);
        bboxMinY = std::min(bboxMinY, y);
        bboxMaxY = std::max(bboxMaxY, endY);
    }
    bboxMinX = LP32::fromInt(bboxMinX);
    bboxMaxX = LP32::fromInt(bboxMaxX);
    bboxMinY = LP32::fromInt(bboxMinY);
    bboxMaxY = LP32::fromInt(bboxMaxY);
}

int SpriteObject::getAnmMsPerFrame(int id) {
    if (id == 474 || id == 480 || id == 485) return 150;
    return 150;
}

void SpriteObject::draw(HdRenderer &r, const Matrix &rootMat) {
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    Matrix::multMatrices(rootMat, GameObject::tmpObjMatrix, Matrix::temp);
    for (size_t i = 0; i < imageIDs.size(); ++i) {
        Matrix::temp.mulVector(LP32::fromInt(xCoords[i]), LP32::fromInt(yCoords[i]));
        float xpos = LP32::toFloat(Matrix::vectorMulRslX);
        float ypos = LP32::toFloat(Matrix::vectorMulRslY);
        if (actionImageIDs[i] > -1) {
            int anmProgress = imageIDs[i];
            int normalAnmTime = (anmProgress != 9999) ? anmProgress : gGame->levelTimer;
            int anmTime = normalAnmTime;
            float alpha = 1.0f;
            if (anmProgress <= 0 && actionImageIDs[i] == 474) {
                anmTime = 1;
                alpha = std::clamp(1.0f - float(std::abs(anmProgress)) / 1500.0f, 0.0f, 1.0f);
            }
            int frameCount = gGame->res.getImageAnimationFrameCount(actionImageIDs[i]);
            int anmFrame = 0;
            if (anmProgress != 9999) {
                int anmLength = (actionImageIDs[i] == 474) ? 750 : ((actionImageIDs[i] == 480 || actionImageIDs[i] == 485) ? 9999 : 0);
                anmFrame = ((anmLength - anmTime) / getAnmMsPerFrame(actionImageIDs[i])) % frameCount;
            } else {
                anmFrame = (anmTime / getAnmMsPerFrame(actionImageIDs[i])) % frameCount;
            }
            anmFrame = std::clamp(anmFrame, 0, frameCount - 1);
            // Smooth hardware alpha fade-out (replaces slow CPU offscreen RGB buffer loop!)
            r.setAlphaOverride(alpha);
            r.drawAnimatedImageRes(xpos, ypos, actionImageIDs[i], anmFrame, true);
            r.setAlphaOverride(1.0f);
        } else {
            r.drawImageRes(xpos, ypos, imageIDs[i], true);
        }
    }
}

void SpriteObject::updatePhysics() {
    GameObject::updatePhysics();
    for (size_t i = 0; i < imageIDs.size(); ++i) {
        if (actionImageIDs[i] > -1) {
            if (imageIDs[i] != 9999) {
                imageIDs[i] = static_cast<int16_t>(imageIDs[i] - gGame->updateDelta);
            }
            if (imageIDs[i] <= 0) {
                if (actionImageIDs[i] != 474) {
                    despawn();
                    return;
                } else if (imageIDs[i] < -1500) {
                    despawn();
                    return;
                }
            }
        }
    }
}

void SpriteObject::onPlayerContact() {
    for (size_t i = 0; i < imageIDs.size(); ++i) {
        int16_t anmImage = -1;
        int16_t anmLength = 0;
        switch (imageIDs[i]) {
            case 118: anmImage = 485; anmLength = 9999; break;
            case 334: anmImage = 474; anmLength = 750;  break;
            case 342: anmImage = 480; anmLength = 9999; break;
        }
        if (anmImage > -1) {
            actionImageIDs[i] = anmImage;
            imageIDs[i] = anmLength;
        }
    }
}

// ============================================================================
// EggObject
// ============================================================================

void EggObject::initialize() {
    bboxMinX = LP32::fromFloat(-45.0f);
    bboxMaxX = LP32::fromFloat(45.0f);
    bboxMinY = LP32::fromFloat(-45.0f);
    bboxMaxY = LP32::fromFloat(45.0f);
}

void EggObject::draw(HdRenderer &r, const Matrix &rootMat) {
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    Matrix::multMatrices(rootMat, GameObject::tmpObjMatrix, Matrix::temp);
    r.drawImageRes(LP32::toFloat(Matrix::temp.translationX), LP32::toFloat(Matrix::temp.translationY), 208, false);
}

// ============================================================================
// TrampolineObject
// ============================================================================

int TrampolineObject::readData(const uint8_t *b, int pos) {
    pos = GameObject::readData(b, pos);
    imageId = readI16(b, pos); pos += 2;
    basePush = static_cast<int8_t>(b[pos++]);
    progress = 0;
    period = 0;
    animFrame = 0;
    switch (BounceGame::getLevelType(gGame->currentLevel)) {
        case 0: imageId = 497; break;
        case 1: imageId = 509; break;
        case 2: imageId = 490; break;
    }
    return pos;
}

void TrampolineObject::initialize() {
    bboxMinX = LP32::fromFloat(-70.0f);
    bboxMaxX = LP32::fromFloat(70.0f);
    bboxMinY = 0;
    bboxMaxY = LP32::fromFloat(95.0f);
}

void TrampolineObject::draw(HdRenderer &r, const Matrix &rootMat) {
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    Matrix::multMatrices(rootMat, GameObject::tmpObjMatrix, Matrix::temp);
    r.drawAnimatedImageRes(LP32::toFloat(Matrix::temp.translationX), LP32::toFloat(Matrix::temp.translationY), imageId, animFrame, false);
}

void TrampolineObject::setJumper(BounceObject *j) {
    if (jumper != j) releaseJumper();
    jumper = j;
    jumper->enablePhysics = false;
    jumper->curXVelocity = 0.0f;
    jumper->curYVelocity = 0.0f;
}

void TrampolineObject::releaseJumper() {
    if (jumper != nullptr) {
        jumper->enablePhysics = true;
        jumper->torqueX = 0.0f;
        jumper->torqueY = 0.0f;
        jumper->reqSkipAccelStretch = true;
        if (jumper == gGame->bounceObj) {
            EventObject::eventVars[1] = BounceGame::CONTROLLER_NORMAL;
        }
    }
}

void TrampolineObject::onPlayerContact() {
    if (!jumper) return;
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    int16_t padH = static_cast<int16_t>(gGame->res.getCompoundSpriteParamEx(
        gGame->res.getImageIdAfterAnimation(imageId, animFrame), 0) & 0xFFFF);
    jumper->localObjectMatrix.translationY = GameObject::tmpObjMatrix.translationY -
        LP32::fromInt(LP32::fromInt(padH) / GameObject::screenSpaceMatrix.m00);
    if (jumper == gGame->bounceObj) {
        EventObject::eventVars[1] = BounceGame::CONTROLLER_FROZEN;
    }
}

void TrampolineObject::updatePhysics() {
    GameObject::updatePhysics();
    if (progress < period) {
        progress += gGame->updateDelta;
        int fc = gGame->res.getImageAnimationFrameCount(imageId);
        if (progress >= period - (period / fc)) {
            if (!isJumpFinished) {
                isJumpFinished = true;
                jumper->curYVelocity = calcPush;
                releaseJumper();
                gGame->audio.playSfx(SfxType::Trampoline);
            }
            animFrame = std::clamp((fc * progress) / period, 0, fc - 1);
        } else {
            animFrame = std::clamp((fc * progress) / period, 0, fc - 1);
            onPlayerContact();
        }
        if (progress >= period) {
            progress = 0;
            period = 0;
            animFrame = 0;
        }
    }
}

// ============================================================================
// CannonObject
// ============================================================================

int CannonObject::readData(const uint8_t *b, int pos) {
    pos = GameObject::readData(b, pos);
    bounceObjId = readI16(b, pos); pos += 2;
    power = static_cast<int8_t>(b[pos++]);
    reloadCooldown = 0;
    isFacingRight = (localObjectMatrix.m00 >= 0);
    animCountdown = 0;
    return pos;
}

void CannonObject::initialize() {
    bboxMinX = LP32::fromInt(-120); bboxMaxX = LP32::fromInt(120);
    bboxMinY = LP32::fromInt(-120); bboxMaxY = LP32::fromInt(120);
    loadAABBMinX = LP32::fromInt(-40); loadAABBMaxX = LP32::fromInt(40);
    loadAABBMinY = LP32::fromInt(-40); loadAABBMaxY = LP32::fromInt(40);
}

void CannonObject::draw(HdRenderer &r, const Matrix &rootMat) {
    if (animCountdown > 0 && gGame->cannonModels.size() >= 12) {
        int curFrame = CANNON_TOTAL_FRAMES - animCountdown;
        int startF = 0, modelFrame = 0;
        for (int k = 0; k < 3 && curFrame >= CANNON_FRAME_LENGTHS[k] + startF; ++k) {
            startF += CANNON_FRAME_LENGTHS[k];
            modelFrame++;
        }
        modelFrame = std::clamp(modelFrame, 0, 2);
        float w = float(curFrame - startF) / float(CANNON_FRAME_LENGTHS[modelFrame]);
        float wi = 1.0f - w;
        for (int i = 0; i < 3; ++i) {
            auto *lerpL = static_cast<GeometryObject*>(gGame->cannonModels[modelFrame * 3 + i].get());
            auto *morph = static_cast<GeometryObject*>(gGame->cannonModels[i + 9].get());
            auto *lerpR = static_cast<GeometryObject*>(gGame->cannonModels[(modelFrame == 2 ? i : (modelFrame + 1) * 3 + i)].get());
            for (size_t v = 0; v < morph->xCoordBuffer.size(); ++v) {
                morph->xCoordBuffer[v] = int32_t(float(lerpL->xCoordBuffer[v]) * wi + float(lerpR->xCoordBuffer[v]) * w);
                morph->yCoordBuffer[v] = int32_t(float(lerpL->yCoordBuffer[v]) * wi + float(lerpR->yCoordBuffer[v]) * w);
            }
        }
    }
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    Matrix::multMatrices(rootMat, GameObject::tmpObjMatrix, Matrix::temp);
    float imgX = LP32::toFloat(Matrix::temp.translationX);
    float imgY = LP32::toFloat(Matrix::temp.translationY);
    if (gGame->cannonModels.size() >= 12) {
        for (int i = 0; i < 3; ++i) {
            GameObject *m = gGame->cannonModels[i + 9].get();
            m->localObjectMatrix.setFromMatrix(localObjectMatrix);
            m->setIsDirtyRecursive();
            m->draw(r, rootMat);
        }
    }
    r.drawImageRes(imgX, imgY, 48, false);
}

void CannonObject::onPlayerContact() {
    if (reloadCooldown == 0 && EventObject::eventVars[1] == BounceGame::CONTROLLER_NORMAL) {
        EventObject::eventVars[1] = BounceGame::CONTROLLER_CANNON;
        gGame->currentCannon = this;
        auto *bounce = static_cast<BounceObject*>(getObjectRoot()->searchByObjId(bounceObjId));
        if (bounce) {
            loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
            bounce->setPosXY(GameObject::tmpObjMatrix.translationX, GameObject::tmpObjMatrix.translationY + 2293760);
            bounce->enablePhysics = false;
            bounce->isVisible = false;
        }
    }
}

void CannonObject::rotateUp() {
    if (animCountdown == 0) {
        Matrix::temp.setRotation(float(gGame->updateDelta) * 0.001f * 3.0f);
        Matrix::temp.translationX = 0; Matrix::temp.translationY = 0;
        localObjectMatrix.mul(Matrix::temp);
        if (isFacingRight && localObjectMatrix.m00 < 0) {
            localObjectMatrix.m00 = 0; localObjectMatrix.m10 = LP32::ONE;
            localObjectMatrix.m01 = -LP32::ONE; localObjectMatrix.m11 = 0;
        }
        if (!isFacingRight && localObjectMatrix.m00 > 0) {
            localObjectMatrix.m00 = 0; localObjectMatrix.m10 = LP32::ONE;
            localObjectMatrix.m01 = LP32::ONE; localObjectMatrix.m11 = 0;
        }
        setIsDirtyRecursive();
    }
}

void CannonObject::rotateDown() {
    if (animCountdown == 0) {
        Matrix::temp.setRotation(float(gGame->updateDelta) * 0.001f * -3.0f);
        Matrix::temp.translationX = 0; Matrix::temp.translationY = 0;
        localObjectMatrix.mul(Matrix::temp);
        if (isFacingRight && localObjectMatrix.m01 > 0) {
            localObjectMatrix.m00 = LP32::ONE; localObjectMatrix.m10 = 0;
            localObjectMatrix.m01 = 0; localObjectMatrix.m11 = LP32::ONE;
        }
        if (!isFacingRight && localObjectMatrix.m01 < 0) {
            localObjectMatrix.m00 = -LP32::ONE; localObjectMatrix.m10 = 0;
            localObjectMatrix.m01 = 0; localObjectMatrix.m11 = LP32::ONE;
        }
        setIsDirtyRecursive();
    }
}

void CannonObject::fire() {
    if (animCountdown == 0) {
        animCountdown = CANNON_TOTAL_FRAMES;
    }
}

void CannonObject::updatePhysics() {
    GameObject::updatePhysics();
    reloadCooldown = std::max(0, reloadCooldown - gGame->updateDelta);
    if (animCountdown > 0) {
        animCountdown -= gGame->updateDelta;
        if (animCountdown <= FIRING_FRAME_LENGTH && EventObject::eventVars[1] == BounceGame::CONTROLLER_CANNON) {
            auto *bounce = static_cast<BounceObject*>(getObjectRoot()->searchByObjId(bounceObjId));
            if (bounce) {
                bounce->lastXVelocity = 0.0f;
                bounce->lastYVelocity = 0.0f;
                bounce->curXVelocity = float((int32_t(power) * localObjectMatrix.m00) >> 12);
                bounce->curYVelocity = float((int32_t(power) * localObjectMatrix.m10) >> 12);
                bounce->isGrounded = false;
                bounce->reqSkipAccelStretch = true;
                bounce->enablePhysics = true;
                bounce->isVisible = true;
                bounce->torqueX = 0.0f;
                bounce->torqueY = 0.0f;
                EventObject::eventVars[1] = BounceGame::CONTROLLER_NORMAL;
                reloadCooldown = 500;
                loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
                GameObject::tmpObjMatrix.mulVector(LP32::fromInt(120), 0);
                bounce->localObjectMatrix.translationX = Matrix::vectorMulRslX;
                bounce->localObjectMatrix.translationY = Matrix::vectorMulRslY;
                gGame->cannonParticle->emitBlast(10, Matrix::vectorMulRslX, Matrix::vectorMulRslY,
                                                 800, 200, localObjectMatrix.m00, localObjectMatrix.m10, 30, 800, 200);
                gGame->audio.playSfx(SfxType::Cannon);
            }
        }
        if (animCountdown <= 0) {
            animCountdown = 0;
            if (gGame->cannonModels.size() >= 12) {
                for (int m = 0; m < 3; ++m) {
                    auto *morph = static_cast<GeometryObject*>(gGame->cannonModels[m + 9].get());
                    auto *baseV = static_cast<GeometryObject*>(gGame->cannonModels[m].get());
                    morph->xCoordBuffer = baseV->xCoordBuffer;
                    morph->yCoordBuffer = baseV->yCoordBuffer;
                }
            }
        }
    }
}

// ============================================================================
// WaterObject
// ============================================================================

int WaterObject::readData(const uint8_t *b, int pos) {
    pos = GameObject::readData(b, pos);
    areaMinX = readI16(b, pos);
    areaMaxY = readI16(b, pos + 2);
    areaMaxX = readI16(b, pos + 4);
    areaMinY = readI16(b, pos + 6);
    pos += 8;
    gravityYTop = static_cast<int8_t>(b[pos++]);
    gravityXRight = static_cast<int8_t>(b[pos++]);
    gravityYBottom = static_cast<int8_t>(b[pos++]);
    gravityXLeft = static_cast<int8_t>(b[pos++]);
    pos++; // skip alpha
    uint32_t col = 0x44000000u | (uint32_t(b[pos]) << 16) | (uint32_t(b[pos + 1]) << 8) | uint32_t(b[pos + 2]);
    uint8_t blue = b[pos + 2];
    pos += 3;
    color = col;
    region = (blue == 16) ? REGION_DEPTHS : REGION_SURFACE;
    if (color != COLOR_AIR_TUNNEL) color = COLOR_WATER;
    areaWidth = static_cast<int16_t>(areaMaxX - areaMinX);
    if (isWater() && region == REGION_SURFACE) {
        int maxSplashVerts = std::max(4, (areaWidth * 50) / 100);
        splashYOffsets.assign(maxSplashVerts, 0);
        maxSplashX = maxSplashVerts << 12;
        ambientParticleTimer = 0;
        vertexCount = maxSplashVerts + 2;
        int maxSX = std::max(4, maxSplashVerts / 20);
        splashLimit = (maxSX << 1) + 2;
        splashIntensity.assign(splashLimit, 0);
        splashSpread.assign(splashLimit, 0);
        splashDirections.assign(splashLimit, 0);
        splashPermanence.assign(splashLimit, 0);
        splashSpeeds.assign(splashLimit, 0);
        splashXPos.assign(splashLimit, 0);
        for (int i = 2; i <= maxSX - 2; ++i) {
            int length = (((maxSplashVerts - 1) << 12) * i) / maxSX;
            int i1 = (((std::abs(gGame->rng.nextInt() % 2) + 24) << 12) << 1) / 9;
            insertSplash(i1, i1 * 3, -1, ((std::abs(gGame->rng.nextInt() % 2) + 10) << 12) / 3, length, 1);
            int i2 = (((std::abs(gGame->rng.nextInt() % 2) + 24) << 12) << 1) / 9;
            insertSplash(i2, i2 * 3, 1, ((std::abs(gGame->rng.nextInt() % 2) + 10) << 12) / 3, length, 1);
        }
    }
    return pos;
}

void WaterObject::initialize() {
    bboxMinX = LP32::fromInt(areaMinX);
    bboxMaxX = LP32::fromInt(areaMaxX);
    bboxMinY = LP32::fromInt(areaMaxY) - LP32::fromInt(30);
    bboxMaxY = LP32::fromInt(areaMinY) + LP32::fromInt(30);
    surfaceY = LP32::fromInt(areaMinY);
}

void WaterObject::insertSplash(int intensity, int spread, int dir, int speed, int xPos, int perm) {
    for (int i = 0; i < splashLimit; ++i) {
        if (splashIntensity[i] == 0) {
            splashIntensity[i] = (intensity * 50) / 100;
            splashSpread[i] = (spread * 50) / 100;
            splashDirections[i] = static_cast<int8_t>(dir);
            splashPermanence[i] = static_cast<int8_t>(perm);
            splashSpeeds[i] = (speed * 50) / 100;
            splashXPos[i] = xPos;
            return;
        }
    }
}

void WaterObject::draw(HdRenderer &r, const Matrix &rootMat) {
    int delta = gGame->updateDelta * gGame->updatesPerDraw;
    if (isWater()) {
        if (!gGame->levelPaused) {
            ambientParticleTimer += delta;
            if (ambientParticleTimer > 150) {
                loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
                int32_t xMin = GameObject::tmpObjMatrix.translationX + LP32::fromInt(areaMinX);
                int32_t xMax = GameObject::tmpObjMatrix.translationX + LP32::fromInt(areaMaxX);
                int32_t yMin = GameObject::tmpObjMatrix.translationY + LP32::fromInt(areaMaxY);
                gGame->bubbleParticle->bubblePopY = GameObject::tmpObjMatrix.translationY + LP32::fromInt(areaMinY);
                gGame->bubbleParticle->maxVelocityY = 60000;
                gGame->bubbleParticle->emitIndependentBursts(1, xMin, yMin, xMax, yMin, 0, 0, 0, 0, 4000, 666);
                ambientParticleTimer = 0;
            }
        }
        if (!gGame->levelPaused && region == REGION_SURFACE) {
            splashTimer += delta;
            std::fill(splashYOffsets.begin(), splashYOffsets.end(), 0);
            int nVerts = static_cast<int>(splashYOffsets.size());
            for (int si = 0; si < splashLimit; ++si) {
                if (splashIntensity[si] == 0) continue;
                if (splashPermanence[si] != 1) {
                    splashIntensity[si] -= ((delta * 28) >> 3);
                    splashSpread[si]    -= ((delta * 12) >> 3);
                    splashSpeeds[si]    -= ((delta * 4) >> 3);
                }
                splashXPos[si] += ((int32_t(splashDirections[si]) * splashSpeeds[si]) * delta) >> 6;
                if (splashSpread[si] <= 0 || splashSpeeds[si] <= 0 || splashIntensity[si] <= 0) {
                    splashIntensity[si] = 0;
                    continue;
                }
                if (splashXPos[si] < 0 || (splashXPos[si] >> 12) >= (maxSplashX >> 12)) {
                    splashDirections[si] = static_cast<int8_t>(-splashDirections[si]);
                    if (splashXPos[si] < 0) splashXPos[si] = 0;
                    else splashXPos[si] = ((maxSplashX >> 12) - 1) << 12;
                    if (splashPermanence[si] != 1) {
                        splashIntensity[si] -= (((delta << 1) * 28) >> 3);
                        splashSpread[si]    -= (((delta << 1) * 12) >> 3);
                        splashSpeeds[si]    -= (((delta << 1) * 4) >> 3);
                    }
                }
                int baseSplash = splashXPos[si] >> 12;
                if (splashIntensity[si] > 0 && baseSplash >= 0 && baseSplash < nVerts) {
                    splashYOffsets[baseSplash] = static_cast<int8_t>(splashYOffsets[baseSplash] + (splashIntensity[si] >> 12));
                    int maxSpread = std::max(1, splashSpread[si] >> 12);
                    int step = 180 / maxSpread;
                    for (int sp = 1; sp < maxSpread; ++sp) {
                        int idx = (step * sp + 90) % 360;
                        int inc = ((splashIntensity[si] * ((BounceGame::SIN_COS_TABLE[idx] + 360) >> 1)) / 360) >> 12;
                        if (baseSplash - sp >= 0) splashYOffsets[baseSplash - sp] = static_cast<int8_t>(splashYOffsets[baseSplash - sp] + inc);
                        if (baseSplash + sp < nVerts) splashYOffsets[baseSplash + sp] = static_cast<int8_t>(splashYOffsets[baseSplash + sp] + inc);
                    }
                }
            }
            for (int i = 1; i + 1 < nVerts; ++i) {
                if (splashYOffsets[i - 1] < splashYOffsets[i] && splashYOffsets[i + 1] < splashYOffsets[i]) {
                    splashYOffsets[i]--;
                }
            }
        }
        loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
        Matrix::multMatrices(rootMat, GameObject::tmpObjMatrix, Matrix::temp);
        Matrix::temp.mulVector(LP32::fromInt(areaMinX), LP32::fromInt(areaMinY));
        float minx = LP32::toFloat(Matrix::vectorMulRslX);
        float miny = LP32::toFloat(Matrix::vectorMulRslY);
        Matrix::temp.mulVector(LP32::fromInt(areaMaxX), LP32::fromInt(areaMaxY));
        float maxx = LP32::toFloat(Matrix::vectorMulRslX);
        float maxy = LP32::toFloat(Matrix::vectorMulRslY);
        uint32_t drawCol = gGame->getStolenColorIfApplicable(color);
        if (region == REGION_SURFACE && !splashYOffsets.empty()) {
            int nV = static_cast<int>(splashYOffsets.size());
            float dx = (maxx - minx) / float(nV);
            std::vector<float> xs; xs.reserve(nV + 3);
            std::vector<float> ys; ys.reserve(nV + 3);
            xs.push_back(maxx); ys.push_back(maxy);
            xs.push_back(minx); ys.push_back(maxy);
            for (int i = 0; i < nV; ++i) {
                float px = (i == nV - 1) ? maxx : (minx + float(i) * dx);
                float py = (i == nV - 1) ? miny : (miny - float(splashYOffsets[i]) * dx);
                xs.push_back(px); ys.push_back(py);
            }
            r.fillPolygon(xs.data(), ys.data(), static_cast<int>(xs.size()), drawCol);
        } else {
            float xs[4] = {minx, maxx, maxx, minx};
            float ys[4] = {miny, miny, maxy, maxy};
            r.fillPolygon(xs, ys, 4, drawCol);
        }
    } else if (!gGame->levelPaused) {
        ambientParticleTimer += delta;
        if (ambientParticleTimer > 150) {
            loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
            int32_t leftX = GameObject::tmpObjMatrix.translationX + LP32::fromInt(areaMinX);
            int32_t rightX = GameObject::tmpObjMatrix.translationX + LP32::fromInt(areaMaxX);
            int32_t topY = GameObject::tmpObjMatrix.translationY + LP32::fromInt(areaMaxY);
            int32_t bottomY = GameObject::tmpObjMatrix.translationY + LP32::fromInt(areaMinY);
            int hG = std::max(std::abs(int(gravityXLeft)), std::abs(int(gravityXRight)));
            int vG = std::max(std::abs(int(gravityYTop)), std::abs(int(gravityYBottom)));
            int dir = 0, disp = 0;
            int32_t xMin, xMax, yMin, yMax;
            if (gravityXLeft + gravityXRight > 0) {
                disp = hG << 7; dir = 90; xMin = xMax = leftX; yMin = topY; yMax = bottomY;
            } else if (gravityXLeft + gravityXRight < 0) {
                disp = hG << 7; dir = 270; xMin = xMax = rightX; yMin = topY; yMax = bottomY;
            } else if (gravityYTop + gravityYBottom > 0) {
                disp = vG << 7; dir = 0; xMin = leftX; xMax = rightX; yMin = yMax = topY;
            } else {
                disp = vG << 7; dir = 180; xMin = leftX; xMax = rightX; yMin = yMax = bottomY;
            }
            gGame->airTunnelParticle->emitIndependentBursts(1, xMin, yMin, xMax, yMax, disp, disp / 8, dir, 0, 2000, 333);
            ambientParticleTimer = 0;
        }
    }
}

void WaterObject::onBounceSurfaceContact(int32_t xposWeight, float splashIntens, int radius, BounceObject *bounce) {
    if (!isWater()) return;
    bounceBubbleTimer = 0;
    splashIntens = std::clamp(splashIntens, -230.0f, 230.0f);
    int absI = static_cast<int>(std::abs(splashIntens));
    if (absI > 45) gGame->audio.playSfx(SfxType::Splash);
    if (region == REGION_SURFACE && !splashYOffsets.empty()) {
        int len = static_cast<int>((int64_t((int(splashYOffsets.size()) - 1) << 12) * xposWeight) >> 16);
        int i3 = (absI * 100 << 12) / 1500;
        int i4 = i3 << 1;
        insertSplash(i3, i4, -1, 20480, len - (radius << 2), 0);
        insertSplash(i3, i4, 1, 20480, len + (radius << 2), 0);
    }
    bounce->torqueX /= 3.0f;
    bounce->torqueY /= 3.0f;
    if (region == REGION_SURFACE) {
        loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
        int32_t splashY = GameObject::tmpObjMatrix.translationY + LP32::fromInt(areaMinY);
        int splashRange = (absI * 500) / 230;
        int cnt = (absI * 6) / 230;
        int life = (absI * 800) / 230;
        gGame->waterSplashParticle->emitBurst(cnt, bounce->localObjectMatrix.translationX, splashY, splashRange, splashRange >> 2, 325, 30, life, life / 6);
        gGame->waterSplashParticle->emitBurst(cnt, bounce->localObjectMatrix.translationX, splashY, splashRange, splashRange >> 2, 35, 30, life, life / 6);
    }
}

void WaterObject::updateBounceSwim(int32_t x, int32_t y, BounceObject *bounce) {
    bounceBubbleTimer += gGame->updateDelta;
    if (gGame->waterSingletonFlag) return;
    float xW = float(x - bboxMinX) / float(std::max(1, bboxMaxX - bboxMinX));
    float yW = float(y - bboxMinY) / float(std::max(1, bboxMaxY - bboxMinY));
    int antiGX = (gravityXLeft < gravityXRight)
        ? int(xW * float(gravityXRight - gravityXLeft)) + gravityXLeft
        : int((1.0f - xW) * float(gravityXLeft - gravityXRight)) + gravityXRight;
    int antiGY = (gravityYBottom < gravityYTop)
        ? int(yW * float(gravityYTop - gravityYBottom)) + gravityYBottom
        : int((1.0f - yW) * float(gravityYBottom - gravityYTop)) + gravityYTop;
    bounce->gravityX += float(antiGX << 5);
    bounce->gravityY += float(antiGY << 5);

    float dt = float(gGame->updateDelta);
    auto damp = [&](float &v) {
        float prev = v;
        v -= (dt * v) / 400.0f;
        if ((prev > 0.0f && v < 0.0f) || (prev < 0.0f && v > 0.0f)) v = 0.0f;
    };
    damp(bounce->torqueX);
    damp(bounce->torqueY);

    if (isWater()) {
        float invG = 1.0f / BounceObject::GRAVITY[bounce->ballForme];
        float slow = dt * 0.0014f;
        auto dampV = [&](float &v) {
            float prev = v;
            v -= (v * invG) * slow;
            if ((prev > 0.0f && v < 0.0f) || (prev < 0.0f && v > 0.0f)) v = 0.0f;
        };
        dampV(bounce->curXVelocity);
        dampV(bounce->curYVelocity);
        if (bounceBubbleTimer > 150) {
            loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
            gGame->bubbleParticle->bubblePopY = GameObject::tmpObjMatrix.translationY + LP32::fromInt(areaMinY);
            gGame->bubbleParticle->maxVelocityY = 60000;
            gGame->bubbleParticle->emitTrail(EventObject::eventVars[4] / 60, bounce->localObjectMatrix.translationX,
                                             bounce->localObjectMatrix.translationY, BounceObject::BALL_DIMENS[0] << 15,
                                             0, 0, 0, 0, 4000, 666);
            bounceBubbleTimer = 0;
        }
        bounce->zCoord = 8;
    }
    gGame->waterSingletonFlag = true;
}

// ============================================================================
// ParticleObject
// ============================================================================

ParticleObject::ParticleObject(int maxP, int ax, int ay, int ambX, int ambY, int fo, int tp,
                               const std::vector<int> &sprites, int animLife, int zc)
    : imageIDs(sprites), type(tp), accelX(ax), accelY(ay),
      ambientVelocityX(ambX), ambientVelocityY(ambY), falloff(fo),
      animationLifespan(animLife), maxParticleCount(maxP) {
    objType = TYPEID;
    zCoord = static_cast<int8_t>(zc);
    particleLifespans.assign(maxP, 0);
    particlePositionsX.assign(maxP, 0);
    particlePositionsY.assign(maxP, 0);
    velocityX.assign(maxP, 0);
    velocityY.assign(maxP, 0);
    particleImageIndices.assign(maxP, 0);
    if (tp == TYPE_SHOWER) {
        showerTimer.assign(maxP, 0);
        showerDir.assign(maxP, 0);
    }
}

void ParticleObject::rotatePoint(int angleDeg, int32_t x, int32_t y, int32_t &outX, int32_t &outY) {
    int idx = ((angleDeg % 360) + 360) % 360;
    int16_t s = BounceGame::SIN_COS_TABLE[idx];
    int16_t c = BounceGame::SIN_COS_TABLE[(idx + 90) % 360];
    outX = static_cast<int32_t>((int64_t(x) * c - int64_t(y) * s) / 360);
    outY = static_cast<int32_t>((int64_t(s) * x + int64_t(c) * y) / 360);
}

void ParticleObject::attachToObject(GameObject *obj) {
    setParent(obj);
    localObjectMatrix = Matrix{};
    renderCalcMatrix.setFromMatrix(localObjectMatrix);
    initialize();
}

void ParticleObject::draw(HdRenderer &r, const Matrix &rootMat) {
    int delta = gGame->updateDelta * gGame->updatesPerDraw;
    int i = 0;
    while (i <= particleCount) {
        particleLifespans[i] -= delta;
        bool dead = (particleLifespans[i] <= 0);
        if (!dead) {
            if (falloff != 0) {
                velocityX[i] -= static_cast<int32_t>((int64_t(velocityX[i]) * falloff * delta) >> 14);
                velocityY[i] -= static_cast<int32_t>((int64_t(velocityY[i]) * falloff * delta) >> 14);
            }
            velocityX[i] += accelX * delta;
            velocityY[i] += accelY * delta;
            if (type == TYPE_BUBBLES && velocityY[i] > maxVelocityY) {
                velocityY[i] = maxVelocityY;
            } else if (type == TYPE_SHOWER) {
                showerTimer[i] = static_cast<int16_t>(showerTimer[i] - delta);
                if (showerTimer[i] <= 0) {
                    showerTimer[i] = static_cast<int16_t>(std::abs(gGame->rng.nextInt() % 200) + 300);
                    showerDir[i] = static_cast<int8_t>(std::abs(gGame->rng.nextInt()) & 3);
                }
                int ang = delta / 2;
                if (showerDir[i] == 1) rotatePoint(ang, velocityX[i], velocityY[i], velocityX[i], velocityY[i]);
                else if (showerDir[i] == 2) rotatePoint(359 - ang, velocityX[i], velocityY[i], velocityX[i], velocityY[i]);
            } else if (type == TYPE_COLLAPSE) {
                rotatePoint(std::max(1, delta / 5), velocityX[i], velocityY[i], velocityX[i], velocityY[i]);
            }
            particlePositionsX[i] += static_cast<int32_t>((int64_t(velocityX[i] + ambientVelocityX) * delta) >> 4);
            particlePositionsY[i] += static_cast<int32_t>((int64_t(velocityY[i] + ambientVelocityY) * delta) >> 4);
        }
        if (type == TYPE_BUBBLES && particlePositionsY[i] >= bubblePopY) dead = true;
        if (!dead) {
            int imgId = imageIDs[particleImageIndices[i] % imageIDs.size()];
            int fc = gGame->res.getImageAnimationFrameCount(imgId);
            int frame = std::clamp((particleLifespans[i] * fc) / std::max(1, animationLifespan), 0, fc - 1);
            rootMat.mulVector(particlePositionsX[i], particlePositionsY[i]);
            r.drawAnimatedImageRes(LP32::toFloat(Matrix::vectorMulRslX), LP32::toFloat(Matrix::vectorMulRslY), imgId, (fc - 1) - frame, false);
            ++i;
        } else {
            if (i != particleCount) {
                particleLifespans[i] = particleLifespans[particleCount];
                particlePositionsX[i] = particlePositionsX[particleCount];
                particlePositionsY[i] = particlePositionsY[particleCount];
                velocityX[i] = velocityX[particleCount];
                velocityY[i] = velocityY[particleCount];
                particleImageIndices[i] = particleImageIndices[particleCount];
            }
            particleCount--;
        }
    }
}

void ParticleObject::emitCircle(int count, int32_t posX, int32_t posY, int dirScaleX, int, int lifeBase, int lifeRange) {
    if (count + 1 + particleCount > maxParticleCount) count = (maxParticleCount - particleCount) - 1;
    if (count <= 0) return;
    for (int i = 0; i < count; ++i) {
        int sinIdx = (i * 360) / count;
        int cosIdx = (sinIdx + 90) % 360;
        particleCount++;
        particleLifespans[particleCount] = lifeRange ? (gGame->rng.nextInt() % lifeRange) + lifeBase : lifeBase;
        particlePositionsX[particleCount] = posX;
        particlePositionsY[particleCount] = posY;
        velocityX[particleCount] = BounceGame::SIN_COS_TABLE[sinIdx] * dirScaleX;
        velocityY[particleCount] = BounceGame::SIN_COS_TABLE[cosIdx] * dirScaleX;
        int n = static_cast<int>(imageIDs.size());
        if (type == TYPE_SPRITE_BY_PARTICLE_NO) {
            particleImageIndices[particleCount] = static_cast<int8_t>(i % n);
        } else if (type == TYPE_SHOWER && this == gGame->winParticle.get()) {
            int8_t idx = static_cast<int8_t>(std::abs(gGame->rng.nextInt() % n));
            if (idx > 1) idx = static_cast<int8_t>(std::abs(gGame->rng.nextInt() % n));
            particleImageIndices[particleCount] = idx;
        } else {
            particleImageIndices[particleCount] = static_cast<int8_t>(std::abs(gGame->rng.nextInt() % n));
        }
    }
}

void ParticleObject::emitBlast(int count, int32_t posX, int32_t posY, int scaleBase, int scaleRange,
                               int32_t dirX, int32_t dirY, int dirBias, int lifeBase, int lifeRange) {
    if (particleCount + count + 1 > maxParticleCount) count = (maxParticleCount - particleCount) - 1;
    if (count <= 0) return;
    int n = static_cast<int>(imageIDs.size());
    for (int i = 0; i < count; ++i) {
        int vs = scaleRange ? (gGame->rng.nextInt() % scaleRange) + scaleBase : scaleBase;
        particleCount++;
        particleLifespans[particleCount] = lifeRange ? (gGame->rng.nextInt() % lifeRange) + lifeBase : lifeBase;
        particlePositionsX[particleCount] = posX;
        particlePositionsY[particleCount] = posY;
        velocityX[particleCount] = static_cast<int32_t>((int64_t(((gGame->rng.nextInt() % dirBias) << 10) + dirX) * vs) >> 8);
        velocityY[particleCount] = static_cast<int32_t>((int64_t(((gGame->rng.nextInt() % dirBias) << 10) + dirY) * vs) >> 8);
        particleImageIndices[particleCount] = static_cast<int8_t>(std::abs(gGame->rng.nextInt() % n));
    }
}

void ParticleObject::emitBurst(int count, int32_t posX, int32_t posY, int dispBase, int dispRange,
                               int dirAngleBase, int dirAngleRange, int lifeBase, int lifeRange) {
    if (count + 1 + particleCount > maxParticleCount) count = (maxParticleCount - particleCount) - 1;
    if (count <= 0) return;
    int n = static_cast<int>(imageIDs.size());
    for (int i = 0; i < count; ++i) {
        int a = dirAngleBase + (gGame->rng.nextInt() % ((dirAngleRange / 2) + 1));
        a = ((a % 360) + 360) % 360;
        int cIdx = (a + 90) % 360;
        int sc = dispRange ? (gGame->rng.nextInt() % dispRange) + dispBase : dispBase;
        particleCount++;
        particleLifespans[particleCount] = lifeRange ? (gGame->rng.nextInt() % lifeRange) + lifeBase : lifeBase;
        particlePositionsX[particleCount] = posX;
        particlePositionsY[particleCount] = posY;
        velocityX[particleCount] = BounceGame::SIN_COS_TABLE[a] * sc;
        velocityY[particleCount] = BounceGame::SIN_COS_TABLE[cIdx] * sc;
        if (type == TYPE_SPRITE_4DIR) {
            if (a >= 35 && a <= 90) particleImageIndices[particleCount] = 2;
            else if (a < 35) particleImageIndices[particleCount] = 3;
            else if (a > 325) particleImageIndices[particleCount] = 1;
            else particleImageIndices[particleCount] = 0;
        } else if (type == TYPE_SPRITE_2DIR) {
            particleImageIndices[particleCount] = (dirAngleBase == 0 || dirAngleBase == 180) ? 0 : 1;
        } else {
            particleImageIndices[particleCount] = static_cast<int8_t>(std::abs(gGame->rng.nextInt() % n));
        }
    }
}

void ParticleObject::emitIndependentBursts(int count, int32_t xMin, int32_t yMin, int32_t xMax, int32_t yMax,
                                           int dispBase, int dispRange, int dirAngleBase, int dirAngleRange, int lifeBase, int lifeRange) {
    int32_t rx = std::max<int32_t>(1, (xMax - xMin) + 1);
    int32_t ry = std::max<int32_t>(1, (yMax - yMin) + 1);
    for (int i = 0; i < count; ++i) {
        emitBurst(1, xMin + std::abs(gGame->rng.nextInt() % rx), yMin + std::abs(gGame->rng.nextInt() % ry),
                  dispBase, dispRange, dirAngleBase, dirAngleRange, lifeBase, lifeRange);
    }
}

void ParticleObject::emitTrail(int count, int32_t posX, int32_t posY, int32_t dim, int dispBase, int dispRange,
                               int dirAngleBase, int dirAngleRange, int lifeBase, int lifeRange) {
    if (count <= 0 || dim <= 0) return;
    int32_t mod = dim * 2 + 1;
    for (int i = 0; i < count; ++i) {
        int32_t dx = 0, dy = 0;
        for (int tries = 0; tries < 16; ++tries) {
            dx = gGame->rng.nextInt() % mod;
            dy = gGame->rng.nextInt() % mod;
            if (int64_t(dx) * dx + int64_t(dy) * dy <= int64_t(dim) * dim) break;
        }
        emitBurst(1, posX + dx, posY + dy, dispBase, dispRange, dirAngleBase, dirAngleRange, lifeBase, lifeRange);
    }
}

// ============================================================================
// EnemyObject
// ============================================================================

static constexpr int kEnemySpeeds[4]  = {6000, 4000, 4000, 10000};
static constexpr int kEnemyWidths[4]  = {50, 100, 100, 150};
static constexpr int kEnemyHeights[4] = {100, 50, 80, 150};

int EnemyObject::readData(const uint8_t *b, int pos) {
    pos = GameObject::readData(b, pos);
    movePoint1X = LP32::fromInt(readI16(b, pos)) + localObjectMatrix.translationX;
    movePoint1Y = LP32::fromInt(readI16(b, pos + 2)) + localObjectMatrix.translationY;
    movePoint2X = LP32::fromInt(readI16(b, pos + 4)) + localObjectMatrix.translationX;
    movePoint2Y = LP32::fromInt(readI16(b, pos + 6)) + localObjectMatrix.translationY;
    pos += 8;
    enemyType = static_cast<int8_t>(b[pos++]);
    curMovePoint = 0;
    rechargeTimer = 0;
    molePeekTimer = 0;
    facingLeft = (movePoint1X < movePoint2X);
    propelType = 1;
    moleWaitTimer = 2000;
    state = 1;
    molePeekPeriod = 800;
    moleIsVulnerable = false;
    if (enemyType == TYPE_STALKER_UNUSED) {
        rechargeTimer = 2000;
        stalkerInitX = movePoint1X = movePoint2X = localObjectMatrix.translationX;
        stalkerInitY = movePoint1Y = movePoint2Y = localObjectMatrix.translationY;
    }
    return pos;
}

void EnemyObject::initialize() {
    int t = std::clamp(int(enemyType), 0, 3);
    bboxMinX = (-kEnemyWidths[t]) << 15;
    bboxMaxX = kEnemyWidths[t] << 15;
    bboxMinY = 0;
    bboxMaxY = kEnemyHeights[t] << 16;
}

void EnemyObject::draw(HdRenderer &r, const Matrix &rootMat) {
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    Matrix::multMatrices(rootMat, GameObject::tmpObjMatrix, Matrix::temp);
    float posX = LP32::toFloat(Matrix::temp.translationX);
    float posY = LP32::toFloat(Matrix::temp.translationY);
    if (enemyType == TYPE_CANDLE) {
        r.drawAnimatedImageRes(posX, posY, 467, (gGame->levelTimer / 50) % 6, false);
    } else if (enemyType == TYPE_MOLE) {
        if (state != 0) {
            int cx = r.clipX(), cy = r.clipY(), cw = r.clipW(), ch = r.clipH();
            int clipH = std::min(ch, std::max(0, int(posY) - cy));
            r.setClip(cx, cy, cw, clipH);
            float peekY = float(molePeekTimer * 61) / float(std::max(1, molePeekPeriod));
            r.drawImageRes(posX, (posY + 61.0f) - peekY, facingLeft ? 189 : 194, false);
            r.setClip(cx, cy, cw, ch);
        }
        r.drawAnimatedImageRes(posX, posY, 504, state == 0 ? (gGame->levelTimer / 150) % 4 : 0, false);
    }
}

void EnemyObject::killAndDropEgg() {
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    int32_t px = GameObject::tmpObjMatrix.translationX;
    int32_t py = GameObject::tmpObjMatrix.translationY;
    int t = std::clamp(int(enemyType), 0, 3);
    gGame->enemyDeathParticle->emitCircle(10, px, ((kEnemyHeights[t] << 16) >> 1) + py, 370, 0, 920, 230);
    despawn();
    gGame->enemyDeadEgg->localObjectMatrix.translationX = px;
    gGame->enemyDeadEgg->localObjectMatrix.translationY = py + LP32::fromInt(30);
    gGame->enemyDeadEgg->renderCalcMatrix.setFromMatrix(localObjectMatrix);
    gGame->enemyDeadEgg->recalcAbsObjectMatrix();
    gGame->enemyDeadEgg->renderCalcMatrix.invert(gGame->enemyDeadEgg->inverseRenderCalcMatrix);
    gGame->audio.playSfx(SfxType::EnemyStomp);
}

void EnemyObject::bounceAwayPlayerOnStomp() {
    if (gGame->bounceObj->curYVelocity < 0.0f) {
        gGame->bounceObj->curYVelocity = -gGame->bounceObj->curYVelocity * 0.5f;
        gGame->bounceObj->curXVelocity *= 0.7f;
    } else {
        gGame->bounceObj->curXVelocity = -gGame->bounceObj->curXVelocity * 0.5f;
        gGame->bounceObj->curYVelocity *= 0.7f;
    }
}

void EnemyObject::onPlayerContact() {
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    int32_t myX = GameObject::tmpObjMatrix.translationX;
    int32_t bX = gGame->bounceObj->localObjectMatrix.translationX;
    if (rechargeTimer <= 0 && propelType == 0 && state == 1) {
        rechargeTimer = 500;
        gGame->bounceObj->pushX += (myX < bX) ? 200.0f : -200.0f;
        gGame->bounceObj->pushY += 400.0f;
        gGame->bounceObj->curXVelocity = 0.0f;
        gGame->bounceObj->curYVelocity = 0.0f;
    } else if (propelType == 1) {
        gGame->bounceObj->pushX += (myX < bX) ? 100.0f : -100.0f;
        gGame->bounceObj->curXVelocity = 0.0f;
        gGame->bounceObj->curYVelocity = 0.0f;
    }
}

void EnemyObject::onPlayerHit() {
    switch (enemyType) {
        case TYPE_CANDLE:
            if (rechargeTimer <= 0) {
                loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
                gGame->bounceObj->pushX += (GameObject::tmpObjMatrix.translationX < gGame->bounceObj->localObjectMatrix.translationX) ? 500.0f : -500.0f;
                gGame->bounceObj->curXVelocity = 0.0f;
                gGame->bounceObj->curYVelocity = 0.0f;
                rechargeTimer = 500;
            }
            break;
        case TYPE_BUMPER_UNUSED:
            if (gGame->bounceObj->ballForme == BounceObject::FORME_BUMPY_CRACKS) killAndDropEgg();
            else BounceGame::setPlayerState(BounceGame::PLAYER_STATE_LOSE);
            break;
        case TYPE_MOLE:
            if (rechargeTimer <= 0 && propelType == 0 && state == 0) {
                molePeekTimer = 0;
                state = 1;
                molePeekPeriod = 200;
            }
            break;
        case TYPE_STALKER_UNUSED:
            BounceGame::setPlayerState(BounceGame::PLAYER_STATE_LOSE);
            localObjectMatrix.translationX = movePoint1X = movePoint2X = stalkerInitX;
            localObjectMatrix.translationY = movePoint1Y = movePoint2Y = stalkerInitY;
            break;
    }
}

void EnemyObject::stomp() {
    if (enemyType == TYPE_CANDLE || enemyType == TYPE_MOLE) {
        bounceAwayPlayerOnStomp();
        killAndDropEgg();
    }
}

void EnemyObject::updatePhysics() {
    setIsDirtyRecursive();
    GameObject::updatePhysics();
    if (gGame->currentLevel == LevelID::FINAL_RIDE && EventObject::eventVars[8] == 5) return;

    int32_t tx = localObjectMatrix.translationX;
    int32_t ty = localObjectMatrix.translationY;
    int t = std::clamp(int(enemyType), 0, 3);
    if (rechargeTimer > 0) {
        rechargeTimer = std::max(0, rechargeTimer - gGame->updateDelta);
    }
    if (enemyType == TYPE_MOLE) {
        if (moleWaitTimer > 0) {
            moleWaitTimer -= gGame->updateDelta;
            if (moleWaitTimer <= 0) {
                if (propelType == 0) {
                    propelType = 1; moleWaitTimer = 2000; state = 1; molePeekPeriod = 800;
                } else {
                    propelType = 0; moleWaitTimer = 5000; state = 2; molePeekPeriod = 800; moleIsVulnerable = true;
                }
            }
        }
        if (state == 1) {
            molePeekTimer += gGame->updateDelta;
            if (molePeekTimer >= molePeekPeriod) {
                if (propelType == 0) { state = 2; molePeekPeriod = 200; }
                molePeekTimer = molePeekPeriod;
            }
        } else if (state == 2) {
            molePeekTimer -= gGame->updateDelta;
            if (molePeekTimer <= 0) {
                state = 0; molePeekTimer = 0; moleIsVulnerable = false;
            }
        }
    }
    int32_t targetTX = (curMovePoint == 0) ? movePoint1X : movePoint2X;
    int32_t targetTY = (curMovePoint == 0) ? movePoint1Y : movePoint2Y;
    int32_t otherX   = (curMovePoint == 0) ? movePoint2X : movePoint1X;

    if (enemyType == TYPE_CANDLE && std::abs(tx - targetTX) > LP32::fromInt(70) && std::abs(tx - otherX) > LP32::fromInt(70)) {
        loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
        int32_t myAbsX = GameObject::tmpObjMatrix.translationX;
        int32_t bX = gGame->bounceObj->localObjectMatrix.translationX;
        if (std::abs(bX - myAbsX) < LP32::fromInt(120) && ((myAbsX < bX && targetTX < tx) || (myAbsX > bX && targetTX > tx))) {
            curMovePoint = (curMovePoint == 0) ? 1 : 0;
            targetTX = (curMovePoint == 0) ? movePoint1X : movePoint2X;
            targetTY = (curMovePoint == 0) ? movePoint1Y : movePoint2Y;
        }
    }

    int32_t xdiff = targetTX - tx;
    int32_t ydiff = targetTY - ty;
    float f5 = float(xdiff >> 16), f6 = float(ydiff >> 16);
    int32_t dist = LP32::fromDouble(std::sqrt(double(f5) * f5 + double(f6) * f6));
    bool xDone = false, yDone = false;
    if (dist != 0) {
        double d3 = double(gGame->updateDelta * kEnemySpeeds[t]) / double(dist);
        int32_t stepX = int32_t(xdiff * d3);
        int32_t stepY = int32_t(ydiff * d3);
        tx += stepX;
        ty += stepY;
        if ((stepX >= 0 && tx >= targetTX) || (stepX <= 0 && tx <= targetTX)) { xDone = true; tx = targetTX; }
        if ((stepY >= 0 && ty >= targetTY) || (stepY <= 0 && ty <= targetTY)) { yDone = true; ty = targetTY; }
    }
    if ((xDone && yDone) || dist == 0) {
        tx = targetTX; ty = targetTY;
        curMovePoint = (curMovePoint == 0) ? 1 : 0;
    }
    if (enemyType != TYPE_MOLE || (propelType == 0 && state == 0)) {
        facingLeft = (localObjectMatrix.translationX < tx);
        localObjectMatrix.translationX = tx;
        localObjectMatrix.translationY = ty;
        renderMatrixIsDirty = true;
        objectMatrixIsDirty = true;
    }
}

// ============================================================================
// EventObject (Complete 33-opcode Cutscene & Gameplay Script VM)
// ============================================================================

int EventObject::readData(const uint8_t *b, int pos) {
    pos = GameObject::readData(b, pos);
    bboxMinX = LP32::fromInt(readI16(b, pos));
    bboxMaxY = LP32::fromInt(readI16(b, pos + 2));
    bboxMaxX = LP32::fromInt(readI16(b, pos + 4));
    bboxMinY = LP32::fromInt(readI16(b, pos + 6));
    pos += 8;
    eventState = static_cast<int8_t>(b[pos++]);
    if (eventState == STATE_ACTIVE) currentEvent = 0;
    triggerByLeave = static_cast<int8_t>(b[pos++]);
    repeatable = static_cast<int8_t>(b[pos++]);
    triggerObjId = readI16(b, pos); pos += 2;
    eventCount = static_cast<int8_t>(b[pos++]);
    events.resize(std::max<int>(0, eventCount));
    for (int i = 0; i < eventCount; ++i) {
        int cmdLen = b[pos++] & 0xFF;
        events[i].assign(b + pos, b + pos + cmdLen);
        pos += cmdLen;
    }
    flags |= FLAG_NODRAW;
    return pos;
}

void EventObject::changeEventState(int newState) {
    switch (eventState) {
        case STATE_WAITING:
            if (newState == STATE_ACTIVE) { eventState = STATE_ACTIVE; currentEvent = 0; }
            else if (newState == STATE_TERMINATED) eventState = STATE_TERMINATED;
            break;
        case STATE_TERMINATED:
            if (newState == STATE_WAITING) { eventState = STATE_WAITING; resetTransformEvents(); }
            break;
        case STATE_ACTIVE:
            if (newState == STATE_TERMINATED || newState == STATE_PAUSED) eventState = static_cast<int8_t>(newState);
            break;
        case STATE_PAUSED:
            if (newState == STATE_ACTIVE) eventState = STATE_ACTIVE;
            break;
    }
}

float EventObject::getFloatEventVar(uint8_t idx) { return intBitsToFloat(eventVars[idx]); }
void EventObject::setFloatEventVar(uint8_t idx, float v) { eventVars[idx] = floatToIntBits(v); }

float EventObject::readFloat(const uint8_t *arr, int off) {
    uint8_t dt = arr[off];
    readPtr = off + 1;
    switch (dt) {
        case 1:  readPtr += 1; return getFloatEventVar(arr[off + 1]);
        case 2:  readPtr += 1; return float(eventVars[arr[off + 1]]);
        case 16: readPtr += 4; return intBitsToFloat(readI32(arr, off + 1));
        case 32: readPtr += 4; return float(readI32(arr, off + 1));
        default: return 0.0f;
    }
}

int32_t EventObject::readInteger(const uint8_t *arr, int off) {
    uint8_t dt = arr[off];
    readPtr = off + 1;
    switch (dt) {
        case 2:  readPtr += 1; return eventVars[arr[off + 1]];
        case 32: readPtr += 4; return readI32(arr, off + 1);
        default: return 0;
    }
}

bool EventObject::arrayContains(GameObject * const arr[2], int count, GameObject *obj) {
    for (int i = 0; i < count; ++i) if (arr[i] == obj) return true;
    return false;
}

void EventObject::resetTransformEvents() {
    currentEvent = -1;
    for (auto &evt : events) {
        if (evt.empty()) continue;
        if (evt[0] == EventCommand::WAIT && evt.size() >= 5) {
            evt[3] = evt[1]; evt[4] = evt[2];
        } else if (evt[0] == EventCommand::OBJ_MOVE && evt.size() >= 19) {
            evt[15] = evt[11]; evt[16] = evt[12]; evt[17] = evt[13]; evt[18] = evt[14];
        } else if (evt[0] == EventCommand::OBJ_ROTATE && evt.size() >= 15) {
            evt[11] = evt[7]; evt[12] = evt[8]; evt[13] = evt[9]; evt[14] = evt[10];
        }
    }
}

bool EventObject::executeEvent(std::vector<uint8_t> &evCmd) {
    if (evCmd.empty()) return true;
    uint8_t *d = evCmd.data();
    auto &evList = *currentEventsPtr;
    switch (d[0]) {
        case EventCommand::MESSAGE: {
            int16_t msg = readI16(d, 1);
            if (!gGame->wasLevelBeaten(LevelID::GAME_CLEAR_LEVEL)) {
                gGame->pushFieldMessage(msg);
            }
            return true;
        }
        case EventCommand::OBJ_ANIMATE: {
            if (GameObject *go = getObjectRoot()->searchByObjId(readI16(d, 1))) {
                go->onPlayerContact();
            }
            return true;
        }
        case EventCommand::EVENT_TERMINATE:
            if (d[1] < evList.size()) evList[d[1]]->changeEventState(STATE_TERMINATED);
            return true;
        case EventCommand::EVENT_CANCEL:
            if (d[1] < evList.size()) evList[d[1]]->changeEventState(STATE_WAITING);
            return true;
        case EventCommand::EVENT_START:
            if (d[1] < evList.size()) evList[d[1]]->changeEventState(STATE_ACTIVE);
            return true;
        case EventCommand::EVENT_PAUSE:
            if (d[1] < evList.size()) evList[d[1]]->changeEventState(STATE_PAUSED);
            return true;
        case EventCommand::WAIT: {
            int16_t waitTime = readI16(d, 3);
            if (waitTime < 0) {
                d[3] = d[1]; d[4] = d[2];
                return true;
            }
            writeI16(d, 3, waitTime - gGame->updateDelta);
            return false;
        }
        case EventCommand::VAR_SET:
            if (d[1] == 1) setFloatEventVar(d[2], readFloat(d, 3));
            else if (d[1] == 2) eventVars[d[2]] = readInteger(d, 3);
            return true;
        case EventCommand::VAR_ADD:
            if (d[1] == 1) setFloatEventVar(d[2], getFloatEventVar(d[2]) + readFloat(d, 3));
            else if (d[1] == 2) eventVars[d[2]] += readInteger(d, 3);
            return true;
        case EventCommand::VAR_SUB:
            if (d[1] == 1) setFloatEventVar(d[2], getFloatEventVar(d[2]) - readFloat(d, 3));
            else if (d[1] == 2) eventVars[d[2]] -= readInteger(d, 3);
            return true;
        case EventCommand::VAR_MUL:
            if (d[1] == 1) setFloatEventVar(d[2], getFloatEventVar(d[2]) * readFloat(d, 3));
            else if (d[1] == 2) eventVars[d[2]] *= readInteger(d, 3);
            return true;
        case EventCommand::VAR_DIV: {
            if (d[1] == 1) { float rhs = readFloat(d, 3); if (rhs != 0.0f) setFloatEventVar(d[2], getFloatEventVar(d[2]) / rhs); }
            else if (d[1] == 2) { int32_t rhs = readInteger(d, 3); if (rhs != 0) eventVars[d[2]] /= rhs; }
            return true;
        }
        case EventCommand::BRANCH_IF_NE:
            if (d[1] == 2) { if (eventVars[d[2]] == readInteger(d, 3)) return true; }
            else if (d[1] == 1 && getFloatEventVar(d[2]) == readFloat(d, 3)) return true;
            currentEvent = static_cast<int8_t>(static_cast<int8_t>(d[readPtr]) - 2);
            return true;
        case EventCommand::BRANCH_IF_EQ:
            if (d[1] == 2) { if (eventVars[d[2]] != readInteger(d, 3)) return true; }
            else if (d[1] == 1 && getFloatEventVar(d[2]) != readFloat(d, 3)) return true;
            currentEvent = static_cast<int8_t>(static_cast<int8_t>(d[readPtr]) - 2);
            return true;
        case EventCommand::BRANCH_IF_GEQ:
            if (d[1] == 2) { if (eventVars[d[2]] < readInteger(d, 3)) return true; }
            else if (d[1] == 1 && getFloatEventVar(d[2]) < readFloat(d, 3)) return true;
            currentEvent = static_cast<int8_t>(static_cast<int8_t>(d[readPtr]) - 2);
            return true;
        case EventCommand::BRANCH_IF_LEQ:
            if (d[1] == 2) { if (eventVars[d[2]] > readInteger(d, 3)) return true; }
            else if (d[1] == 1 && getFloatEventVar(d[2]) > readFloat(d, 3)) return true;
            currentEvent = static_cast<int8_t>(static_cast<int8_t>(d[readPtr]) - 2);
            return true;
        case EventCommand::OBJ_MOVE: {
            GameObject *mo = getObjectRoot()->searchByObjId(readI16(d, 1));
            if (!mo) return true;
            int32_t counter = readI32(d, 15);
            int32_t delta = gGame->updateDelta;
            if (delta >= counter) {
                d[15] = d[11]; d[16] = d[12]; d[17] = d[13]; d[18] = d[14];
                delta = counter;
            }
            mo->localObjectMatrix.translationX += readI32(d, 3) * delta;
            mo->localObjectMatrix.translationY += readI32(d, 7) * delta;
            mo->setIsDirtyRecursive();
            mo->setBBoxIsDirty();
            int32_t newCounter = counter - delta;
            if (newCounter <= 0) return true;
            writeI32(d, 15, newCounter);
            return false;
        }
        case EventCommand::OBJ_ROTATE: {
            GameObject *ro = getObjectRoot()->searchByObjId(readI16(d, 1));
            if (!ro) return true;
            int32_t counter = readI32(d, 11);
            int32_t duration = readI32(d, 7);
            int32_t delta = gGame->updateDelta;
            if (counter == duration) {
                writeI32(d, 15, ro->localObjectMatrix.m00);
                writeI32(d, 19, ro->localObjectMatrix.m01);
                writeI32(d, 23, ro->localObjectMatrix.m10);
                writeI32(d, 27, ro->localObjectMatrix.m11);
            }
            if (counter - delta <= 0) {
                d[11] = d[7]; d[12] = d[8]; d[13] = d[9]; d[14] = d[10];
                counter = 0;
            }
            float rot = LP32::toFloat(static_cast<int32_t>((int64_t(readI32(d, 3)) * (duration - counter)) / std::max(1, duration)));
            Matrix::temp.setRotation(rot);
            Matrix::temp.translationX = 0; Matrix::temp.translationY = 0;
            ro->localObjectMatrix.m00 = readI32(d, 15);
            ro->localObjectMatrix.m01 = readI32(d, 19);
            ro->localObjectMatrix.m10 = readI32(d, 23);
            ro->localObjectMatrix.m11 = readI32(d, 27);
            ro->localObjectMatrix.mul(Matrix::temp);
            ro->setIsDirtyRecursive();
            ro->setBBoxIsDirty();
            int32_t newCounter = counter - delta;
            if (newCounter <= 0) return true;
            writeI32(d, 11, newCounter);
            return false;
        }
        case EventCommand::OBJ_SETPOS: {
            GameObject *dest = getObjectRoot()->searchByObjId(readI16(d, 1));
            if (dest) {
                int16_t srcId = readI16(d, 3);
                if (srcId < 0) {
                    dest->localObjectMatrix.translationX = readI32(d, 5);
                    dest->localObjectMatrix.translationY = readI32(d, 9);
                } else if (GameObject *src = getObjectRoot()->searchByObjId(srcId)) {
                    src->loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
                    int32_t sx = GameObject::tmpObjMatrix.translationX;
                    int32_t sy = GameObject::tmpObjMatrix.translationY;
                    dest->localObjectMatrix.translationX = 0;
                    dest->localObjectMatrix.translationY = 0;
                    dest->objectMatrixIsDirty = true;
                    dest->loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
                    GameObject::tmpObjMatrix.invert(Matrix::temp);
                    Matrix::temp.mulVector(sx, sy);
                    dest->localObjectMatrix.translationX = Matrix::vectorMulRslX;
                    dest->localObjectMatrix.translationY = Matrix::vectorMulRslY;
                }
                dest->setIsDirtyRecursive();
                dest->setBBoxIsDirty();
                dest->loadObjectMatrixToTarget(dest->renderCalcMatrix);
            }
            return true;
        }
        case EventCommand::OBJ_ATTACH: {
            int16_t whoId = readI16(d, 1);
            int16_t toId = readI16(d, 3);
            if (GameObject *who = GameObject::dummyParent->searchByObjId(whoId)) {
                if (GameObject *to = getObjectRoot()->searchByObjId(toId)) {
                    who->setParent(to);
                    who->setBBoxIsDirty();
                }
            }
            return true;
        }
        case EventCommand::OBJ_DETACH: {
            if (GameObject *who = getObjectRoot()->searchByObjId(readI16(d, 1))) {
                who->setBBoxIsDirty();
                who->setParent(GameObject::dummyParent);
            }
            return true;
        }
        case EventCommand::BRANCH:
            currentEvent = static_cast<int8_t>(static_cast<int8_t>(d[1]) - 2);
            return true;
        case EventCommand::NOP:
            return true;
        case EventCommand::END:
            eventState = (repeatable == 1) ? STATE_WAITING : STATE_TERMINATED;
            return true;
        case EventCommand::WAIT_ACTOR_GONE:
            return !arrayContains(lastActorsInArea, lastAreaActorCount, getObjectRoot()->searchByObjId(readI16(d, 1)));
        case EventCommand::CHECKPOINT:
            gGame->checkpointPosX = renderCalcMatrix.translationX;
            gGame->checkpointPosY = renderCalcMatrix.translationY;
            gGame->audio.playSfx(SfxType::Checkpoint);
            return true;
        case EventCommand::PUSH: {
            GameObject *t = getObjectRoot()->searchByObjId(readI16(d, 1));
            if (t && t->objType == BounceObject::TYPEID) {
                auto *bo = static_cast<BounceObject*>(t);
                bo->pushX += float(readI16(d, 3));
                bo->pushY += float(readI16(d, 5));
            }
            return true;
        }
        case EventCommand::GRAVITATE: {
            GameObject *t = getObjectRoot()->searchByObjId(readI16(d, 1));
            if (t && t->objType == BounceObject::TYPEID) {
                auto *bo = static_cast<BounceObject*>(t);
                bo->gravityX += float(readI16(d, 3));
                bo->gravityY += float(readI16(d, 5));
            }
            return true;
        }
        case EventCommand::ACCELERATE: {
            GameObject *t = getObjectRoot()->searchByObjId(readI16(d, 1));
            if (t && t->objType == BounceObject::TYPEID) {
                auto *bo = static_cast<BounceObject*>(t);
                bo->curXVelocity += float(readI16(d, 3));
                bo->curYVelocity += float(readI16(d, 5));
            }
            return true;
        }
        case EventCommand::OBJ_SET_FLAGS: {
            if (GameObject *obj = getObjectRoot()->searchByObjId(readI16(d, 1))) {
                int32_t mask = readI32(d, 3);
                int32_t vals = readI32(d, 7);
                if (mask & 1) {
                    obj->flags = (obj->flags & ~FLAG_Z_COORD_MASK) | (vals & FLAG_Z_COORD_MASK);
                    obj->zCoord = static_cast<int8_t>((obj->flags & FLAG_Z_COORD_MASK) - 16);
                }
                if (mask & FLAG_NOCOLLIDE) {
                    obj->flags = (obj->flags & ~FLAG_NOCOLLIDE) | (vals & FLAG_NOCOLLIDE);
                }
                if (mask & FLAG_NODRAW) {
                    obj->flags = (obj->flags & ~FLAG_NODRAW) | (vals & FLAG_NODRAW);
                    if (obj->objType == SpriteObject::TYPEID) {
                        auto *sp = static_cast<SpriteObject*>(obj);
                        if (!sp->imageIDs.empty() && sp->imageIDs[0] == 358) {
                            sp->loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
                            gGame->colorMachineDestroyParticle->emitIndependentBursts(
                                24,
                                sp->bboxMinX + LP32::fromInt(60) + GameObject::tmpObjMatrix.translationX,
                                sp->bboxMinY + LP32::fromInt(60) + GameObject::tmpObjMatrix.translationY,
                                (sp->bboxMaxX - LP32::fromInt(60)) + GameObject::tmpObjMatrix.translationX,
                                (sp->bboxMaxY - LP32::fromInt(60)) + GameObject::tmpObjMatrix.translationY,
                                840, 0, 0, 360, 2040, 510);
                        }
                    }
                }
                if (mask & 256) {
                    obj->flags = (obj->flags & ~256) | (vals & 256);
                }
            }
            return true;
        }
        case EventCommand::CAMERA_TARGET:
            GameObject::cameraTarget = getObjectRoot()->searchByObjId(readI16(d, 1));
            return true;
        case EventCommand::CAMERA_SETPARAM:
            gGame->reqCameraSnap = (d[1] == 1);
            GameObject::cameraBounceFactor = readI16(d, 2);
            GameObject::cameraStabilizeSpeed = readI16(d, 4);
            return true;
        case EventCommand::CAMERA_SETPARAM_DEFAULT:
            gGame->reqCameraSnap = false;
            GameObject::cameraBounceFactor = 90;
            GameObject::cameraStabilizeSpeed = 140;
            return true;
        default:
            return true;
    }
}

void EventObject::updateEvents(std::vector<EventObject*> &evList) {
    currentEventsPtr = &evList;
    GameObject *candidates[2] = {nullptr, nullptr};
    for (EventObject *ev : evList) {
        candidates[0] = candidates[1] = nullptr;
        if (ev->triggerByLeave == 0) {
            for (int i = 0; i < ev->queuedAreaActorCount; ++i) {
                if (!arrayContains(ev->lastActorsInArea, ev->lastAreaActorCount, ev->actorsInAreaQueue[i])) {
                    candidates[i] = ev->actorsInAreaQueue[i];
                }
            }
        } else {
            for (int i = 0; i < ev->lastAreaActorCount; ++i) {
                if (!arrayContains(ev->actorsInAreaQueue, ev->queuedAreaActorCount, ev->lastActorsInArea[i])) {
                    candidates[i] = ev->lastActorsInArea[i];
                }
            }
        }
        for (int i = 0; i < 2; ++i) {
            if (candidates[i] && (ev->triggerObjId <= -1 || candidates[i]->getObjectId() == ev->triggerObjId)) {
                ev->changeEventState(STATE_ACTIVE);
                break;
            }
        }
        for (int i = 0; i < 2; ++i) {
            ev->lastActorsInArea[i] = ev->actorsInAreaQueue[i];
            ev->actorsInAreaQueue[i] = nullptr;
        }
        ev->lastAreaActorCount = ev->queuedAreaActorCount;
        ev->queuedAreaActorCount = 0;
    }

    for (EventObject *ev : evList) {
        int guard = 0;
        while (guard++ < 256 && ev->isChildOf(gGame->rootLevelObj) &&
               ev->eventState == STATE_ACTIVE && ev->currentEvent >= 0 &&
               ev->currentEvent < ev->eventCount &&
               ev->executeEvent(ev->events[ev->currentEvent])) {
            if (ev->currentEvent < -1) ev->currentEvent = -1;
            ev->currentEvent++;
            if (ev->currentEvent >= ev->eventCount) {
                if (ev->repeatable == 1) {
                    ev->eventState = STATE_WAITING;
                    ev->resetTransformEvents();
                } else {
                    ev->eventState = STATE_TERMINATED;
                }
            }
        }
    }
}

void EventObject::checkBounceEventTrigger(std::vector<EventObject*> &evList, BounceObject *bounce) {
    if (!bounce) return;
    int32_t bw = bounce->bboxMaxX - bounce->bboxMinX;
    int32_t bh = bounce->bboxMaxY - bounce->bboxMinY;
    int32_t half = (bw < bh ? bh : bw) >> 1;
    for (EventObject *ev : evList) {
        if (ev->eventState == STATE_TERMINATED) continue;
        ev->loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
        GameObject::tmpObjMatrix.invert(Matrix::temp);
        Matrix::temp.mulVector(bounce->renderCalcMatrix.translationX, bounce->renderCalcMatrix.translationY);
        int32_t oldX = Matrix::vectorMulRslX, oldY = Matrix::vectorMulRslY;
        Matrix::temp.mulVector(bounce->localObjectMatrix.translationX, bounce->localObjectMatrix.translationY);
        int32_t newX = Matrix::vectorMulRslX, newY = Matrix::vectorMulRslY;
        int32_t minX = ev->bboxMinX - half, minY = ev->bboxMinY - half;
        int32_t maxX = ev->bboxMaxX + half, maxY = ev->bboxMaxY + half;
        if ((aabbCheckBoundCross(oldX, oldY, newX, newY, minX, minY, maxX, maxY) ||
             aabbContainsPoint(newX, newY, minX, minY, maxX, maxY)) && ev->queuedAreaActorCount < 2) {
            ev->actorsInAreaQueue[ev->queuedAreaActorCount++] = bounce;
        }
    }
}

// ============================================================================
// BounceObject (Player & Friends: Full Physics + 3 Forms + HD Vector Draw!)
// ============================================================================

namespace {
constexpr int kEyeAnimIDs[5] = {458, 460, 454, 452, 456};
constexpr int16_t kBumpyRotSprites[32] = {
    211, 212, 223, 234, 237, 238, 239, 240, 241, 242, 213,
    214, 215, 216, 217, 218, 219, 220, 221, 222, 224, 225,
    226, 227, 228, 229, 230, 231, 232, 233, 235, 236
};
constexpr uint32_t kWollyColors[6] = {
    0xFFEDEDEDu, 0xFF0064BCu, 0xFFEDEDEDu, 0xFFE11900u, 0xFFEDEDEDu, 0xFFE8DF05u
};
constexpr float kBaseGravityY = -400.0f;
constexpr float kFriction[3] = {0.6f, 0.3f, 0.6f};
constexpr float kRicochet[3] = {0.1f, 0.1f, 0.1f};
constexpr float kMoveAccel[3] = {500.0f, 350.0f, 312.5f};
constexpr float kMaxMoveSpeed[3] = {280.0f, 350.0f, 150.0f};
constexpr float kMidairSuppress[3] = {1.5f, 2.5f, 1.2f};
constexpr float kJumpAccel[3] = {288.0f, 255.0f, 162.5f};
const float kMaxJumpSlopeInv = std::cos(0.9599310755729675f); // cos(55 deg)
constexpr float kLp32ToFloat = 1.52587890625e-5f;
} // namespace

BounceObject::BounceObject(bool player) : isPlayer(player) {
    objType = TYPEID;
    if (isPlayer) resetStretch();
}

void BounceObject::updateScreenSpaceConstants() {
    for (int i = 0; i < 3; ++i) {
        BALL_DIMENS_SCREENSPACE[i] = ((BALL_DIMENS[i] * GameObject::screenSpaceMatrix.m00) >> 16) + 1;
    }
}

void BounceObject::initialize() {
    bboxMinX = LP32::fromInt(-BALL_DIMENS[ballForme]);
    bboxMaxX = LP32::fromInt(BALL_DIMENS[ballForme]);
    bboxMinY = LP32::fromInt(-BALL_DIMENS[ballForme]);
    bboxMaxY = LP32::fromInt(BALL_DIMENS[ballForme]);
}

void BounceObject::setPosXY(int32_t posX, int32_t posY) {
    resetPhysics();
    localObjectMatrix.translationX = posX;
    localObjectMatrix.translationY = posY;
    renderCalcMatrix.translationX = posX;
    renderCalcMatrix.translationY = posY;
    reqSkipAccelStretch = true;
    if (isPlayer) {
        lastXVelocity = 0.0f;
        lastYVelocity = 0.0f;
        resetStretch();
    }
    objectMatrixIsDirty = true;
}

void BounceObject::resetPhysics() {
    curXVelocity = curYVelocity = 0.0f;
    pushX = pushY = 0.0f;
    gravityX = gravityY = 0.0f;
    torqueX = torqueY = 0.0f;
}

void BounceObject::resetStretch() {
    for (int i = 0; i < 4; ++i) {
        reqStretchMagnitudes[i] = stretchResults[i] = stretchResultsAbs[i] = stretchMagnitudes[i] = 0;
    }
}

void BounceObject::stretchInDirection(int dir, int32_t mag) {
    mag = std::clamp(mag, -70, 70);
    reqStretchMagnitudes[dir] += mag;
}

bool BounceObject::aabbIntersectRay(int32_t minX, int32_t minY, int32_t width, int32_t height,
                                    int32_t rayx1, int32_t rayy1, int32_t rayx2, int32_t rayy2, int32_t epsilon) {
    int64_t l2 = (int64_t(rayx1) * height) >> 16;
    int64_t l3 = (int64_t(rayy1) * width) >> 16;
    int64_t l4 = (int64_t(rayx2) * height) >> 16;
    int64_t l5 = (int64_t(rayy2) * width) >> 16;
    int64_t l6 = l2 - l3 - l4 + l5;
    if (l6 == 0) return false;
    int64_t l7 = ((l2 - l3 + ((int64_t(width) * minY) >> 16) - ((int64_t(height) * minX) >> 16)) << 16) / l6;
    if (l7 < 0 || l7 > LP32::ONE) return false;
    int64_t weight = (int64_t(rayx1) * (rayy2 - minY) + int64_t(rayy1) * (minX - rayx2) +
                      int64_t(rayx2) * minY - int64_t(rayy2) * minX) / l6;
    if (weight >= 0 && weight <= LP32::ONE) {
        aabbRayWeight = static_cast<int32_t>(weight);
        aabbRayX = static_cast<int32_t>(int64_t(minX) + ((weight * width) >> 16));
        aabbRayY = static_cast<int32_t>(int64_t(minY) + ((weight * height) >> 16));
        aabbRayResult = false;
        return true;
    }
    if (weight < 0) {
        int64_t l9 = int64_t(minX) - rayx1;
        int64_t l10 = int64_t(rayx2) - rayx1;
        int64_t l11 = int64_t(minY) - rayy1;
        int64_t l12 = int64_t(rayy2) - rayy1;
        int64_t l13 = (l9 * l10 + l11 * l12) >> 16;
        if (l13 <= 0) return false;
        int64_t l14 = (l10 * l10 + l12 * l12) >> 16;
        if (l13 >= l14 || l14 == 0) return false;
        l13 = (l13 << 16) / l14;
        int64_t l15 = int64_t(rayx1) + ((l13 * l10) >> 16);
        int64_t l16 = l15 - minX;
        int64_t l17 = int64_t(rayy1) + ((l13 * l12) >> 16);
        int64_t l18 = l17 - minY;
        int64_t l19 = (l16 * l16 + l18 * l18) >> 16;
        if (l19 > int64_t(epsilon)) return false;
        aabbRayWeight = 0;
        aabbRayX = static_cast<int32_t>(l15);
        aabbRayY = static_cast<int32_t>(l17);
        aabbRayResult = true;
        return true;
    }
    return false;
}

bool BounceObject::intersectCircleVertex(int32_t i, int32_t i2, int32_t i3, int32_t i4,
                                         int32_t i5, int32_t i6, int32_t i7, int32_t i8) {
    int64_t j = int64_t(i) - i6;
    int64_t j2 = int64_t(i2) - i7;
    int64_t j3 = ((int64_t(i3) * j) + (int64_t(i4) * j2)) >> 16;
    if (j3 >= 0) return false;
    int64_t j4 = (((j * j) + (j2 * j2)) >> 16) - (int64_t(i8) * i8 << 16);
    if (j4 <= 0) {
        aabbRayWeight = 0;
        int32_t sq = static_cast<int32_t>(std::sqrt(double(j * j + j2 * j2)));
        int32_t i9 = 0, i10 = 0;
        if (sq != 0) {
            i9  = static_cast<int32_t>((int64_t(i8) * j << 16) / sq);
            i10 = static_cast<int32_t>((int64_t(i8) * j2 << 16) / sq);
        }
        aabbRayX = i9 + i6;
        aabbRayY = i10 + i7;
        aabbRayResult = true;
        return true;
    }
    int64_t j5 = ((j3 * j3) >> 16) - j4;
    if (j5 < 0) return false;
    int64_t sq2 = (-j3) - static_cast<int64_t>(static_cast<int32_t>(std::sqrt(double(j5 << 16))));
    if (sq2 > int64_t(i5) || i5 == 0) return false;
    aabbRayWeight = static_cast<int32_t>((sq2 << 16) / i5);
    aabbRayX = static_cast<int32_t>(int64_t(i) + ((int64_t(i3) * sq2) >> 16));
    aabbRayY = static_cast<int32_t>(((sq2 * int64_t(i4)) >> 16) + int64_t(i2));
    aabbRayResult = false;
    return true;
}

void BounceObject::registCollPoint(GeometryObject *geom, int32_t t, int32_t x, int32_t y, int32_t nx, int32_t ny, bool z) {
    if (collPointCount >= MAX_COLLISION_POINTS) return;
    if (t > 0) {
        collPointsX[collPointCount] = renderCalcMatrix.translationX + static_cast<int32_t>((int64_t(x) * t) >> 16);
        collPointsY[collPointCount] = renderCalcMatrix.translationY + static_cast<int32_t>((int64_t(y) * t) >> 16);
        collIsPenetrating[collPointCount] = z;
        geom->renderCalcMatrix.mulDirection(nx, ny);
        int32_t i6 = Matrix::vectorMulRslX, i7 = Matrix::vectorMulRslY;
        geom->loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
        GameObject::tmpObjMatrix.mulDirection(nx, ny);
        int32_t i8 = Matrix::vectorMulRslX, i9 = Matrix::vectorMulRslY;
        collNormX[collPointCount] = static_cast<int32_t>(((int64_t(i6) * (LP32::ONE - t)) + (int64_t(i8) * t)) >> 16);
        collNormY[collPointCount] = static_cast<int32_t>(((int64_t(i7) * (LP32::ONE - t)) + (int64_t(i9) * t)) >> 16);
    } else if (t == 0) {
        geom->renderCalcMatrix.mulVector(aabbRayX, aabbRayY);
        collPointsX[collPointCount] = Matrix::vectorMulRslX;
        collPointsY[collPointCount] = Matrix::vectorMulRslY;
        collIsPenetrating[collPointCount] = z;
        geom->renderCalcMatrix.mulVector(nx, ny);
        collNormX[collPointCount] = Matrix::vectorMulRslX;
        collNormY[collPointCount] = Matrix::vectorMulRslY;
    } else {
        return;
    }
    geom->renderCalcMatrix.mulVector(aabbRayX, aabbRayY);
    int32_t i10 = Matrix::vectorMulRslX, i11 = Matrix::vectorMulRslY;
    geom->loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    GameObject::tmpObjMatrix.mulVector(aabbRayX, aabbRayY);
    collGeomMoveX[collPointCount] = Matrix::vectorMulRslX - i10;
    collGeomMoveY[collPointCount] = Matrix::vectorMulRslY - i11;
    collPointCount++;
    if (geom->event > -1) {
        if (GameObject *ev = getObjectRoot()->searchByObjId(geom->event)) {
            if (ev->objType == EventObject::TYPEID) {
                static_cast<EventObject*>(ev)->changeEventState(EventObject::STATE_ACTIVE);
            }
        }
    }
}

void BounceObject::checkCollisions(GameObject *startNode) {
    for (int iter = 2; iter < 10; ++iter) {
        collPointCount = 0;
        int32_t ballDiam = LP32::fromInt(BALL_DIMENS[ballForme]);
        int32_t ballDiamSq = LP32::fromInt(BALL_DIMENS[ballForme] * BALL_DIMENS[ballForme]);
        int32_t xChange = localObjectMatrix.translationX - renderCalcMatrix.translationX;
        int32_t yChange = localObjectMatrix.translationY - renderCalcMatrix.translationY;

        GameObject *other = startNode;
        while (other != nullptr) {
            other->inverseRenderCalcMatrix.mulVector(renderCalcMatrix.translationX, renderCalcMatrix.translationY);
            int32_t xRel = Matrix::vectorMulRslX, yRel = Matrix::vectorMulRslY;
            if (other->objectMatrixIsDirty) other->recalcAbsObjectMatrix();
            other->invAbsoluteObjectMatrix.mulVector(localObjectMatrix.translationX, localObjectMatrix.translationY);
            int32_t newXRel = Matrix::vectorMulRslX, newYRel = Matrix::vectorMulRslY;

            int32_t lowX = std::min(xRel, newXRel), highX = std::max(xRel, newXRel);
            int32_t lowY = std::min(yRel, newYRel), highY = std::max(yRel, newYRel);
            int32_t cMinX = lowX - ballDiam, cMinY = lowY - ballDiam;
            int32_t cMaxX = highX + ballDiam, cMaxY = highY + ballDiam;

            if (!aabbIntersects(other->allBBoxMinX, other->allBBoxMinY, other->allBBoxMaxX, other->allBBoxMaxY, cMinX, cMinY, cMaxX, cMaxY)) {
                other = other->getNextNode(startNode);
                continue;
            }
            if ((other->flags & FLAG_NOCOLLIDE) != 0) {
                other = other->getNextNodeDescendToChildren(startNode);
                continue;
            }

            switch (other->objType) {
                case GeometryObject::TYPEID: {
                    auto *geom = static_cast<GeometryObject*>(other);
                    bool computedDir = false;
                    int32_t i24 = 0, i25 = 0, i26 = 0, i27 = 0, i28 = 0;
                    int vCnt = geom->getVertexCount() - 1;
                    for (int vi = 0; vi < vCnt; ++vi) {
                        int32_t x1 = geom->xCoordBuffer[vi], y1 = geom->yCoordBuffer[vi];
                        int32_t x2 = geom->xCoordBuffer[vi + 1], y2 = geom->yCoordBuffer[vi + 1];
                        if (aabbIntersects(std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2), cMinX, cMinY, cMaxX, cMaxY)) {
                            if (!computedDir) {
                                computedDir = true;
                                i24 = newXRel - xRel;
                                i25 = newYRel - yRel;
                                i26 = static_cast<int32_t>(std::sqrt(double(int64_t(i24) * i24 + int64_t(i25) * i25)));
                                if (i26 != 0) {
                                    i27 = static_cast<int32_t>((int64_t(i24) << 16) / i26);
                                    i28 = static_cast<int32_t>((int64_t(i25) << 16) / i26);
                                }
                            }
                            int32_t lineYDim = y1 - y2;
                            int32_t lineXDimNeg = -(x1 - x2);
                            int32_t sq = static_cast<int32_t>(std::sqrt(double(int64_t(lineYDim) * lineYDim + int64_t(lineXDimNeg) * lineXDimNeg)));
                            if (sq == 0) continue;
                            int32_t i37 = static_cast<int32_t>((int64_t(lineYDim) * BALL_DIMENS[ballForme] << 16) / sq);
                            int32_t i38 = static_cast<int32_t>((int64_t(lineXDimNeg) * BALL_DIMENS[ballForme] << 16) / sq);
                            if (int64_t(i24) * lineYDim + int64_t(i25) * lineXDimNeg < 0) {
                                if (aabbIntersectRay(xRel, yRel, i24, i25, x1 + i37, y1 + i38, x2 + i37, y2 + i38, ballDiamSq)) {
                                    registCollPoint(geom, aabbRayWeight, xChange, yChange, lineYDim, lineXDimNeg, aabbRayResult);
                                }
                                if (intersectCircleVertex(xRel, yRel, i27, i28, i26, x1, y1, BALL_DIMENS[ballForme])) {
                                    registCollPoint(geom, aabbRayWeight, xChange, yChange, aabbRayX - x1, aabbRayY - y1, aabbRayResult);
                                }
                                if (intersectCircleVertex(xRel, yRel, i27, i28, i26, x2, y2, BALL_DIMENS[ballForme])) {
                                    registCollPoint(geom, aabbRayWeight, xChange, yChange, aabbRayX - x2, aabbRayY - y2, aabbRayResult);
                                }
                            }
                        }
                    }
                    other = other->getNextNodeDescendToChildren(startNode);
                    break;
                }
                case WaterObject::TYPEID: {
                    auto *water = static_cast<WaterObject*>(other);
                    int32_t wMinX = LP32::fromInt(water->areaMinX);
                    if (aabbIntersectRay(wMinX, LP32::fromInt(water->areaMinY), LP32::fromInt(water->areaMaxX) - wMinX, 0,
                                         xRel, yRel, newXRel, newYRel, 0)) {
                        water->onBounceSurfaceContact(aabbRayWeight, curYVelocity, BALL_DIMENS[ballForme], this);
                    }
                    if (newYRel - ballDiam < water->surfaceY) {
                        water->updateBounceSwim(newXRel, newYRel - ballDiam, this);
                    }
                    other = other->getNextNodeDescendToChildren(startNode);
                    break;
                }
                case CannonObject::TYPEID: {
                    auto *cannon = static_cast<CannonObject*>(other);
                    if (aabbCheckBoundCross(xRel, yRel, newXRel, newYRel, cannon->loadAABBMinX, cannon->loadAABBMinY, cannon->loadAABBMaxX, cannon->loadAABBMaxY)) {
                        cannon->onPlayerContact();
                    }
                    other = other->getNextNodeDescendToChildren(startNode);
                    break;
                }
                case TrampolineObject::TYPEID: {
                    auto *pad = static_cast<TrampolineObject*>(other);
                    if (aabbIntersectRay(LP32::fromInt(-70), LP32::fromInt(95), LP32::fromInt(140), 0,
                                         xRel, yRel, newXRel, newYRel, 0)) {
                        if (curYVelocity < 0.0f) {
                            int yvLim = std::clamp(-int(curYVelocity), 100, 1000);
                            pad->period = ((1100 - yvLim) >> 1) + 20;
                            pad->progress = pad->period / gGame->res.getImageAnimationFrameCount(pad->imageId);
                            float bp = (float(pad->basePush) * 2.0f) / 100.0f;
                            pad->calcPush = std::min(-curYVelocity * bp, 400.0f * bp);
                            pad->setJumper(this);
                            pad->isJumpFinished = false;
                            pad->onPlayerContact();
                        }
                    }
                    other = other->getNextNodeDescendToChildren(startNode);
                    break;
                }
                case EggObject::TYPEID: {
                    auto *egg = static_cast<EggObject*>(other);
                    other = other->getNextNodeDescendToChildren(startNode);
                    int32_t dx = newXRel >> 16, dy = newYRel >> 16;
                    if (dx * dx + dy * dy < 2025) {
                        egg->loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
                        gGame->eggCollectParticle->emitCircle(8, GameObject::tmpObjMatrix.translationX, GameObject::tmpObjMatrix.translationY, 540, 0, 540, 0);
                        gGame->audio.playSfx(SfxType::Egg);
                        if (egg == gGame->enemyDeadEgg.get()) {
                            gGame->eggCount++;
                            egg->localObjectMatrix.translationX = LP32::fromInt(30000);
                            egg->localObjectMatrix.translationY = LP32::fromInt(30000);
                            egg->renderCalcMatrix.setFromMatrix(egg->localObjectMatrix);
                            egg->renderCalcMatrix.invert(egg->inverseRenderCalcMatrix);
                            egg->objectMatrixIsDirty = true;
                        } else {
                            egg->despawn();
                            gGame->eggCount++;
                        }
                    }
                    break;
                }
                case EnemyObject::TYPEID: {
                    auto *en = static_cast<EnemyObject*>(other);
                    other = other->getNextNodeDescendToChildren(startNode);
                    bool isStomp = false;
                    if (en->enemyType == EnemyObject::TYPE_CANDLE ||
                        (en->enemyType == EnemyObject::TYPE_MOLE && (en->propelType == 1 || en->moleIsVulnerable))) {
                        isStomp = aabbCheckBoundCross(xRel, yRel, newXRel, newYRel,
                                                      en->bboxMinX, en->bboxMinY + (((en->bboxMaxY - en->bboxMinY) << 1) / 3),
                                                      en->bboxMaxX, en->bboxMaxY);
                    }
                    if (isStomp) {
                        en->stomp();
                    } else {
                        if (aabbCheckBoundCross(xRel, yRel, newXRel, newYRel, en->bboxMinX, en->bboxMinY, en->bboxMaxX, en->bboxMaxY)) {
                            en->onPlayerHit();
                        }
                        if (en->enemyType == EnemyObject::TYPE_MOLE) {
                            int32_t topY = en->bboxMinY + ((((en->molePeekTimer * 100) / std::max(1, en->molePeekPeriod)) * (en->bboxMaxY - en->bboxMinY)) / 100);
                            if (aabbCheckBoundCross(xRel, yRel, newXRel, newYRel, en->bboxMinX, en->bboxMinY, en->bboxMaxX, topY)) {
                                en->onPlayerContact();
                            }
                        }
                    }
                    break;
                }
                default:
                    other = other->getNextNodeDescendToChildren(startNode);
                    break;
            }
        }

        if (collPointCount == 0) break;

        int64_t nearestDist = INT64_MAX;
        int nearestIdx = -1;
        for (int ci = 0; ci < collPointCount; ++ci) {
            int64_t dx = int64_t(collPointsX[ci]) - renderCalcMatrix.translationX;
            int64_t dy = int64_t(collPointsY[ci]) - renderCalcMatrix.translationY;
            int64_t d2 = dx * dx + dy * dy;
            if (collIsPenetrating[ci]) d2 = -d2;
            if (d2 <= 0x271000000000LL && d2 < nearestDist) {
                nearestDist = d2;
                nearestIdx = ci;
            }
        }
        if (nearestIdx != -1) {
            float f3 = 1000.0f / float(std::max(1, gGame->updateDelta));
            float f4 = float(collPointsX[nearestIdx]) * kLp32ToFloat;
            float f5 = float(collPointsY[nearestIdx]) * kLp32ToFloat;
            float f6 = float(collNormX[nearestIdx]) * kLp32ToFloat;
            float f7 = float(collNormY[nearestIdx]) * kLp32ToFloat;
            float nlen = std::sqrt(f6 * f6 + f7 * f7);
            if (nlen < 1e-6f) break;
            float invN = 1.0f / nlen;
            float xslope = invN * f6;
            float yslope = invN * f7;
            float f10 = float(collGeomMoveX[nearestIdx]) * kLp32ToFloat;
            float f11 = float(collGeomMoveY[nearestIdx]) * kLp32ToFloat;
            float f12 = f10 * xslope + f11 * yslope;
            float f13 = f12 * xslope, f14 = f12 * yslope;
            if (f12 < 0.0f) { f13 = -f13; f14 = -f14; }
            float f15 = f10 * f3, f16 = f11 * f3;
            float f17 = float(localObjectMatrix.translationX - collPointsX[nearestIdx]) * kLp32ToFloat;
            float f18 = float(localObjectMatrix.translationY - collPointsY[nearestIdx]) * kLp32ToFloat;
            float f19 = f10 + f4, f20 = f11 + f5;
            float f21 = f17 * xslope + f18 * yslope;
            float f22 = f21 * xslope, f23 = f21 * yslope;
            float ric = kRicochet[ballForme];
            float f24 = f13 + f4 + ((f17 - f22) - f22 * ric) + 0.01f * xslope;
            float f25 = f14 + f5 + ((f18 - f23) - f23 * ric) + 0.01f * yslope;
            float f26 = curXVelocity * xslope + curYVelocity * yslope;
            float f27 = f26 * xslope, f28 = f26 * yslope;
            float f29 = (curXVelocity - f27) - f27 * ric;
            float f30 = (curYVelocity - f28) - f28 * ric;
            float f31 = f15 * xslope + f16 * yslope;
            curXVelocity = f29 + f31 * xslope;
            curYVelocity = f30 + f31 * yslope;
            float f32 = curXVelocity - f15, f33 = curYVelocity - f16;
            float sq3 = std::sqrt(f32 * f32 + f33 * f33);
            float f34 = sq3 != 0.0f ? f32 / sq3 : 0.0f;
            float f35 = sq3 != 0.0f ? f33 / sq3 : 0.0f;
            float f36 = -(kBaseGravityY * yslope) * kFriction[ballForme] * GRAVITY[ballForme];
            float f37 = f34 * f36, f38 = f35 * f36;
            float f39 = f3 * GRAVITY[ballForme];
            float f40 = f32 * f39, f41 = f33 * f39;
            if (f40 * f40 + f41 * f41 < f37 * f37 + f38 * f38) {
                gravityX -= f40; gravityY -= f41;
            } else {
                gravityX -= f37; gravityY -= f38;
            }
            torqueX = torqueX * (1.0f - torqueFalloff) + torqueFalloff * f32;
            torqueY = torqueY * (1.0f - torqueFalloff) + torqueFalloff * f33;
            airTimeCounter = 0.0f;
            isGrounded = true;
            slopeSinAbs = xslope;
            slopeCosAbs = yslope;
            renderCalcMatrix.translationX = LP32::fromFloat(f19);
            renderCalcMatrix.translationY = LP32::fromFloat(f20);
            localObjectMatrix.translationX = LP32::fromFloat(f24);
            localObjectMatrix.translationY = LP32::fromFloat(f25);
            recalcAbsObjectMatrix();
            renderCalcMatrix.invert(inverseRenderCalcMatrix);
            collPointCount = 0;
        }
    }
    airTimeCounter += float(gGame->updateDelta) * 0.001f;
    if (airTimeCounter > 0.25f) isGrounded = false;
}

void BounceObject::fillStretchedCircle(float cx, float cy, float radius, float stretchRadius, uint32_t color,
                                       HdRenderer &r, bool writeStretchBuffer, bool plusOneW) {
    r.setColor(color);
    int i6 = 2;
    float yShift = float((stretchResultsAbs[1] + stretchDirBalance[1]) >> 10);
    for (int axis = 0; axis < 4; ++axis) {
        float w = radius - float((stretchResultsAbs[i6] + stretchDirBalance[i6]) >> 10) * radius / stretchRadius;
        float h = radius - float((stretchResultsAbs[axis >> 1] + stretchDirBalance[axis >> 1]) >> 10) * radius / stretchRadius;
        if (plusOneW) w += 1.0f;
        w = std::max(1.0f, w);
        h = std::max(1.0f, h);
        if (writeStretchBuffer) {
            stretchBuffer[axis] = int32_t(std::min(w, h));
        }
        r.fillArc(cx - w, (cy - h) + yShift, w * 2.0f, h * 2.0f, float(axis * 90), 90.0f);
        if (axis == 0) i6++;
        if (axis == 2) i6--;
    }
}

void BounceObject::draw(HdRenderer &r, const Matrix &rootMat) {
    if (!isVisible) return;
    loadObjectMatrixToTarget(GameObject::tmpObjMatrix);
    Matrix::multMatrices(rootMat, GameObject::tmpObjMatrix, Matrix::temp);
    float ballX = LP32::toFloat(Matrix::temp.translationX);
    float ballY = LP32::toFloat(Matrix::temp.translationY);
    Matrix::temp.mulVector(-LP32::fromInt(BALL_DIMENS[ballForme]), LP32::fromInt(BALL_DIMENS[ballForme]));
    float ballTLX = LP32::toFloat(Matrix::vectorMulRslX);
    float ballTLY = LP32::toFloat(Matrix::vectorMulRslY);
    float ballHalfX = ballX - ballTLX;
    float ballHalfY = ballY - ballTLY;

    if (!isPlayer) {
        r.setColor(0xFFED1C24u);
        r.fillArc(ballTLX, ballTLY, ballHalfX * 2.0f, ballHalfY * 2.0f, 0.0f, 360.0f);
        return;
    }

    float fadeAlpha = (fadeColor != 0) ? std::clamp(1.0f - float(fadeColor >> 24) / 255.0f, 0.0f, 1.0f) : 1.0f;
    r.setAlphaOverride(fadeAlpha);

    switch (ballForme) {
        case FORME_BOUNCE: {
            for (int a = 0; a < 4; ++a) {
                stretchDirBalance[a] = 0;
                for (int b = 0; b < 4; ++b) {
                    if (a != b) stretchDirBalance[a] -= stretchResultsAbs[b] >> 1;
                }
                stretchBuffer[a] = 999;
            }
            float br = float(BALL_DIMENS_SCREENSPACE[ballForme]);
            fillStretchedCircle(ballX, ballY, br + 2.0f, br + 2.0f, 0xFF000000u, r, false, false);
            fillStretchedCircle(ballX, ballY, br, br, 0xFFED1C24u, r, true, false);
            float innerR = br * 0.90f;
            fillStretchedCircle(ballX, ballY + 2.0f, innerR, br, 0xFFAF1100u, r, false, false);
            fillStretchedCircle(ballX + 1.0f, ballY - 1.0f, innerR, br, 0xFFED1C24u, r, false, true);

            Matrix::temp.setRotation(5.3f);
            int i16 = stretchBuffer[1] >> 1;
            int i17 = (stretchBuffer[1] - i16) + 1;
            float hlX = ballX + float((Matrix::temp.m00 * i17) >> 16);
            float hlY = ballY + float((i17 * Matrix::temp.m10) >> 16);

            float posBase = float((stretchResultsAbs[1] + stretchDirBalance[1]) >> 10);
            for (int i20 = 0; i20 < 12; ++i20) {
                int dotRes = (i20 & 1) + 31;
                int pct = 100 - (i20 << 2);
                Matrix::temp.setRotation(rotation + float(i20) * 0.8f);
                for (int q = 0; q < 4; ++q) {
                    int rad = ((stretchBuffer[q] - (stretchBuffer[q] >> 2)) * pct) / 100;
                    float dx = ballX + LP32::toFloat(Matrix::temp.m00 * rad);
                    float dy = ballY + LP32::toFloat(Matrix::temp.m10 * rad);
                    if ((q == 0 && dx >= ballX && dy <= ballY) ||
                        (q == 1 && dx <= ballX && dy <= ballY) ||
                        (q == 2 && dx <= ballX && dy >= ballY) ||
                        (q == 3 && dx >= ballX && dy >= ballY)) {
                        r.drawImageRes(dx, (q == 0 ? dy : dy + posBase), dotRes, false);
                        break;
                    }
                }
            }
            r.drawImageRes(ballX, ballY, 17, false);
            fillStretchedCircle(hlX, hlY, float(i16 >> 1), br, 0xFFFFFFFFu, r, false, false);
            r.drawImageRes(ballX, ballY, 28, false);

            if (gGame->isSuperBounceUnlocked && !gGame->levelPaused) {
                superBounceParticleTimer += gGame->updateDelta * gGame->updatesPerDraw;
                if (superBounceParticleTimer > 150) {
                    gGame->superBounceParticle->emitTrail(EventObject::eventVars[4] / 120,
                                                          localObjectMatrix.translationX, localObjectMatrix.translationY,
                                                          BALL_DIMENS[0] << 15, 0, 0, 0, 0, 1000, 166);
                    superBounceParticleTimer = 0;
                }
            }
            break;
        }
        case FORME_BUMPY_CRACKS: {
            int deg = int(std::fmod(double(rotation) * 180.0 / 3.1415926535, 360.0));
            if (deg < 0) deg += 360;
            int idx = std::clamp(31 - int(float(deg) / 11.25f), 0, 31);
            r.drawImageRes(ballX, ballY, kBumpyRotSprites[idx], false);
            break;
        }
        case FORME_WOLLY: {
            float wCw = ballHalfX * 0.25f;
            float bw = float(BALL_DIMENS_SCREENSPACE[ballForme] << 1);
            float degRot = float(double(rotation) * 180.0 / 3.1415926535);
            r.setColor(0xFF000000u);
            r.fillArc(ballTLX - 2.0f, ballTLY - 2.0f, bw + 4.0f, bw + 4.0f, 0.0f, 360.0f);
            for (int seg = 0; seg < 6; ++seg) {
                r.setColor(kWollyColors[seg]);
                r.fillArc(ballTLX, ballTLY, bw, bw, float(seg * 60) - degRot, 60.0f);
            }
            r.setColor(kWollyColors[0]);
            r.fillArc(ballX - wCw, ballY - wCw, wCw * 2.0f, wCw * 2.0f, 0.0f, 360.0f);
            r.drawImageRes(ballX, ballY, 5, false);
            break;
        }
    }

    // Expressive big eyes!
    if (eyeFrame == 1 || BounceGame::getPlayerState() == BounceGame::PLAYER_STATE_LOSE_UPDATE) {
        r.drawImageRes(ballX, ballY, 20, false);
    } else if (eyeFrame == 2 || eyeFrame == 3) {
        int eyeId = (eyeFrame == 3) ? 447 : 462;
        int fc = (eyeFrame == 3) ? 4 : 2;
        int fi = std::clamp((idleAnimTimer * fc) / 600, 0, fc - 1);
        r.drawAnimatedImageRes(ballX, ballY, eyeId, (fc - 1) - fi, false);
    } else if (eyeFrame >= 4 && eyeFrame <= 8) {
        r.drawAnimatedImageRes(ballX, ballY, kEyeAnimIDs[eyeFrame - 4], 0, false);
    } else if (BounceGame::getPlayerState() == BounceGame::PLAYER_STATE_WIN_UPDATE) {
        r.drawAnimatedImageRes(ballX, ballY, 465, 0, false);
    }

    r.setAlphaOverride(1.0f);
}

void BounceObject::updatePhysics() {
    setIsDirtyRecursive();
    GameObject::updatePhysics();
    objectMatrixIsDirty = true;
    if (!enablePhysics) return;

    gravityY += kBaseGravityY * GRAVITY[ballForme];
    if (isPlayer) {
        if (!reqSkipAccelStretch) {
            float xa = curXVelocity - lastXVelocity;
            float ya = curYVelocity - lastYVelocity;
            if (xa > 0.0f) stretchInDirection(3, ((int(xa) >> 2) << 1) / 3);
            else stretchInDirection(2, ((-int(xa) >> 2) << 1) / 3);
            if (ya > 0.0f) stretchInDirection(1, ((int(ya) >> 2) << 1) / 3);
            else stretchInDirection(0, ((-int(ya) >> 2) << 1) / 3);
        }
        reqSkipAccelStretch = false;
    }

    float dt = float(gGame->updateDelta) * 0.001f;
    if (isPlayer) { lastXVelocity = curXVelocity; lastYVelocity = curYVelocity; }
    float invG = 1.0f / GRAVITY[ballForme];
    curXVelocity += gravityX * invG * dt + pushX * invG;
    curYVelocity += gravityY * invG * dt + pushY * invG;
    localObjectMatrix.translationX += LP32::fromFloat(curXVelocity * dt);
    localObjectMatrix.translationY += LP32::fromFloat(curYVelocity * dt);
    gravityX = gravityY = pushX = pushY = 0.0f;

    float f7 = torqueX * slopeSinAbs + torqueY * slopeCosAbs;
    float f8 = slopeSinAbs * f7, f9 = slopeCosAbs * f7;
    float f = (f7 >= 0.0f) ? (torqueX - f8) : (torqueX + f8);
    float f2 = (f7 >= 0.0f) ? (torqueY - f9) : (torqueY + f9);
    float sq = dt * (std::sqrt(f * f + f2 * f2) / float(BALL_DIMENS[ballForme]));
    rotation += ((f2 * slopeSinAbs - f * slopeCosAbs > 0.0f) ? -sq : sq);

    airTimeCounter += dt;
    if (airTimeCounter > 0.25f) isGrounded = false;

    curVelocity = std::sqrt(curXVelocity * curXVelocity + curYVelocity * curYVelocity);
    if (curVelocity > 999.0f) {
        float invV = 999.0f / curVelocity;
        curXVelocity *= invV; curYVelocity *= invV; curVelocity = 999.0f;
    }

    if (isPlayer) {
        int ud = gGame->updateDelta;
        for (int axis = 0; axis < 4; ++axis) {
            stretchMagnitudes[axis] += reqStretchMagnitudes[axis] << 16;
            reqStretchMagnitudes[axis] = 0;
            stretchMagnitudes[axis] = std::clamp<int32_t>(stretchMagnitudes[axis], -(70 << 16), 70 << 16);
            stretchResults[axis] += stretchMagnitudes[axis] * ud;
            stretchResultsAbs[axis] = static_cast<int32_t>((int64_t(stretchResults[axis] >> 16) * GameObject::screenSpaceMatrix.m00) >> 16);
            stretchMagnitudes[axis] += static_cast<int32_t>((int64_t(ud) * 7LL * -int64_t(stretchResults[axis])) >> 16);
            stretchMagnitudes[axis] -= static_cast<int32_t>((int64_t(ud) * 120LL * int64_t(stretchMagnitudes[axis])) >> 16);
        }

        if (idleAnimTimer > 0) {
            idleAnimTimer -= ud;
            idleAnimStartTimer = 3000;
            if (idleAnimTimer <= 0) {
                if (eyeFrame < 2 || eyeFrame > 8) {
                    idleAnimTimer = 0; eyeFrame = 0;
                } else {
                    int nf = (std::abs(gGame->rng.nextInt() % 3) == 0) ? 3 : (std::abs(gGame->rng.nextInt() % 6) + 3);
                    eyeFrame = nf;
                    idleAnimTimer = (nf == 3) ? 600 : 1500;
                }
            }
        } else if (BounceGame::getPlayerState() == BounceGame::PLAYER_STATE_PLAY &&
                   EventObject::eventVars[1] == BounceGame::CONTROLLER_NORMAL &&
                   std::abs(curXVelocity) < 40.0f && std::abs(curYVelocity) < 40.0f) {
            idleAnimStartTimer -= ud;
            if (idleAnimStartTimer <= 0) {
                idleAnimTimer = 600; eyeFrame = 2; idleAnimStartTimer = 3000;
            }
        }
        if (std::abs(curXVelocity) >= 40.0f || std::abs(curYVelocity) >= 40.0f) {
            if (eyeFrame != 1) eyeFrame = 0;
            idleAnimStartTimer = 3000;
        }
    }

    if (fadeColor != 0) {
        int a = int(fadeColor >> 24);
        int dec = std::max(1, gGame->updateDelta / 2);
        a = std::max(0, a - dec);
        fadeColor = uint32_t(a) << 24;
    }
}

void BounceObject::updateDeathAnimation() {
    setIsDirtyRecursive();
    GameObject::updatePhysics();
    resetStretch();
    int t = 3000 - gGame->exitWaitTimer;
    if (t <= 1000) {
        localObjectMatrix.translationY = (int32_t(BounceGame::SIN_COS_TABLE[(t / 5) % 360]) << 14) + gGame->deathBaseY;
    } else {
        localObjectMatrix.translationY = (gGame->deathBaseY + (int32_t(BounceGame::SIN_COS_TABLE[200]) << 14)) - ((t - 1000) * 22500);
    }
}

void BounceObject::jump(bool small) {
    if (slopeCosAbs > kMaxJumpSlopeInv && isGrounded) {
        pushY += small ? (kJumpAccel[ballForme] * 0.5f) : kJumpAccel[ballForme];
        isGrounded = false;
        if (isPlayer) {
            int s = small ? -27 : -53;
            stretchInDirection(0, s);
            stretchInDirection(1, s);
            if (!small) gGame->audio.playSfx(SfxType::Jump);
        }
    }
}

void BounceObject::moveLeft() {
    float boost = (gGame->isSuperBounceUnlocked && ballForme == FORME_BOUNCE) ? 50.0f : 0.0f;
    if (curXVelocity > -kMaxMoveSpeed[ballForme] - boost) {
        gravityX -= isGrounded ? (kMoveAccel[ballForme] + boost) : ((kMoveAccel[ballForme] + boost) / kMidairSuppress[ballForme]);
    }
}

void BounceObject::moveRight() {
    float boost = (gGame->isSuperBounceUnlocked && ballForme == FORME_BOUNCE) ? 50.0f : 0.0f;
    if (curXVelocity < kMaxMoveSpeed[ballForme] + boost) {
        gravityX += isGrounded ? (kMoveAccel[ballForme] + boost) : ((kMoveAccel[ballForme] + boost) / kMidairSuppress[ballForme]);
    }
}

void BounceObject::cycleForme() {
    int prev = ballForme;
    ballForme++;
    if (ballForme > 2 || ballForme > gGame->getUnlockedFormeCount()) ballForme = 0;
    if (ballForme != prev) gGame->audio.playSfx(SfxType::FormSwitch);
    initialize();
}

} // namespace bt
