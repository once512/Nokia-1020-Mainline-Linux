#pragma once
// Resource loader for Bounce Tales (2008) binary packs (/a, /b, /be, /bv, bf..bu, lang.xx)
// Supports 4x HD xBRZ sprite atlases + instant zh-CN / English localization.

#include "bt_types.h"
#include <QImage>
#include <QString>
#include <cstdint>
#include <string>
#include <vector>

namespace bt {

struct ResourceInfo {
    std::string path;
    int32_t skipOffset = -1;
    int32_t readLength = 0;
    bool exists() const { return readLength != 0; }
};

struct ResourceBatch {
    uint8_t resType = 0;
    int16_t mainResId = -1;
    std::vector<int16_t> subResIds;
};

struct ResidentResHeader {
    int16_t type = 0;
    int16_t resId = -1;
};

struct ImageMap {
    int8_t width = -1;
    int8_t height = -1;
    int8_t originX = -1;
    int8_t originY = -1;
    int8_t atlasX = -1;
    int8_t atlasY = -1;
    int8_t imageId = -1;

    void clear() { width = height = originX = originY = atlasX = atlasY = imageId = -1; }

    int getParam(int paramId) const {
        switch (paramId) {
            case ImageMapParam::ATLAS_X:  return static_cast<uint8_t>(atlasX);
            case ImageMapParam::ATLAS_Y:  return static_cast<uint8_t>(atlasY);
            case ImageMapParam::WIDTH:    return static_cast<uint8_t>(width);
            case ImageMapParam::HEIGHT:   return static_cast<uint8_t>(height);
            case ImageMapParam::ORIGIN_X: return originX;
            case ImageMapParam::ORIGIN_Y: return originY;
            case ImageMapParam::IMAGE_ID: return static_cast<uint8_t>(imageId);
            default: return 0;
        }
    }
};

struct ImageMapEx {
    int16_t resBatchId = -1;
    int16_t offset = -1;
    void clear() { resBatchId = -1; offset = -1; }
};

struct SpriteDrawLeaf {
    int imageId;
    int drawX, drawY;
    int atlasX, atlasY;
    int width, height;
};

class ResourceManager {
public:
    static constexpr int kNumImageMaps = 326;
    static constexpr int kNumImageMapsEx = 214;
    static constexpr int kNumImages = 46;

    bool init(const std::string &packDir);

    // Load/unload batch (in HD C++ port we keep batches lightweight and instant)
    void loadBatch(int batchId);
    void unloadBatch(int batchId);
    bool isBatchLoaded(int batchId) const;
    void loadResidentSet(int setId);

    const std::vector<uint8_t>* getLoadedResData(int batchId) const;

    // Image map queries (exact 1:1 with GameRuntime.java)
    int getImgResIdx(int imgMapIdx) const;
    int getImageMapParam(int mapId, int paramId) const;
    int getImageAnimationFrameCount(int imageId) const;
    int getImageIdAfterAnimation(int imageId, int frame) const;
    int32_t getCompoundSpriteParamEx(int imgMapId, int paramIndex) const;

    // Expand simple or compound ImageMap into leaf draws (preserving draw order)
    void collectDrawLeaves(int xpos, int ypos, int mapId, std::vector<SpriteDrawLeaf> &out) const;

    // Image atlas access (lazy-loads 4x HD QImage on first draw, plus integer scale factor 4 or 1)
    const QImage* getAtlasImage(int imageId, int *scaleOut = nullptr);
    bool isParallaxImageId(int imageId) const;

    // Localization (91 canonical MessageID strings, zh-CN or original English)
    void setUseChinese(bool zh) { m_useChinese = zh; }
    bool useChinese() const { return m_useChinese; }
    QString getMessage(int msgId) const;
    QString getMessage(int msgId, int param) const;
    QString getMessage(int msgId, const QString &param) const;

    const std::string& packDir() const { return m_packDir; }
    std::string audioDir() const { return m_packDir + "/audio"; }

private:
    bool readFileBytes(const std::string &relPath, std::vector<uint8_t> &out) const;
    void loadStrings();

    std::string m_packDir;
    std::vector<ResourceInfo> m_infos;
    std::vector<ResourceBatch> m_batches;
    std::vector<ResidentResHeader> m_residents;
    std::vector<std::vector<int16_t>> m_residentSets;

    std::vector<std::vector<uint8_t>> m_loadedData;
    std::vector<bool> m_isLoaded;

    ImageMap m_imageMaps[kNumImageMaps];
    ImageMapEx m_imageMapsEx[kNumImageMapsEx];
    std::string m_atlasFileName[kNumImages];
    QImage m_atlases[kNumImages];
    int m_atlasScale[kNumImages] = {};
    bool m_atlasLoaded[kNumImages] = {};

    QString m_enStrings[MessageID::COUNT];
    bool m_useChinese = true;
};

} // namespace bt
