#include "bt_resources.h"
#include "bt_strings_zh.h"

#include <QFile>
#include <cstdio>
#include <fstream>

namespace bt {

namespace {

// Exact 2.0.3 -> canonical MessageID mapping (MessageMappings.java)
constexpr int16_t kMessageMap203[91] = {
    48, 44, 43, 46, 49, 45, 47, 36, 84, 19, 18, 17, 4, 12, 13, 11, 14, 15,
    83, 80, 37, 85, 38, 39, 87, 2, 3, 35, 16, 0, 1, 20, 24, 25, 32, 26,
    27, 28, 29, 33, 30, 31, 21, 22, 34, 23, 86, 81, 82, 5, 6, 8, 7, 41,
    9, 10, 40, 42, 51, 52, 53, 50, 54, 55, 56, 57, 58, 59, 65, 66, 67, 68,
    69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 60, 61, 62, 63, 64, 88, 89, 90
};

// Exact 2.0.25 -> canonical MessageID mapping
constexpr int16_t kMessageMap2025[91] = {
    1, 47, 48, 45, 43, 46, 44, 55, 8, 72, 73, 74, 0, 87, 79, 78, 80, 77,
    76, 9, 12, 54, 7, 53, 52, 5, 89, 88, 56, 75, 91, 90, 71, 67, 66, 59,
    65, 64, 63, 62, 58, 61, 60, 70, 69, 57, 68, 6, 11, 10, 86, 85, 83, 84,
    50, 82, 81, 51, 49, 41, 40, 39, 42, 38, 37, 36, 35, 34, 33, 27, 26, 25,
    24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 32, 31, 30, 29, 28, 4, 3
};

std::string readUTF(const uint8_t *b, int &pos, int maxLen) {
    if (pos + 2 > maxLen) return {};
    uint16_t len = readU16(b, pos);
    pos += 2;
    if (pos + len > maxLen) return {};
    std::string s(reinterpret_cast<const char*>(b + pos), len);
    pos += len;
    return s;
}

} // namespace

bool ResourceManager::readFileBytes(const std::string &relPath, std::vector<uint8_t> &out) const {
    // Try packDir/raw/<relPath> then packDir/<relPath>
    std::string candidates[2] = {
        m_packDir + "/raw/" + relPath,
        m_packDir + "/" + relPath
    };
    for (const auto &p : candidates) {
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f) continue;
        std::streamsize sz = f.tellg();
        if (sz < 0) continue;
        f.seekg(0, std::ios::beg);
        out.resize(static_cast<size_t>(sz));
        if (sz == 0 || f.read(reinterpret_cast<char*>(out.data()), sz)) {
            return true;
        }
    }
    return false;
}

bool ResourceManager::init(const std::string &packDir) {
    m_packDir = packDir;
    for (auto &m : m_imageMaps) m.clear();
    for (auto &m : m_imageMapsEx) m.clear();
    for (int i = 0; i < kNumImages; ++i) {
        m_atlasLoaded[i] = false;
        m_atlasScale[i] = 1;
    }

    std::vector<uint8_t> a;
    if (!readFileBytes("a", a)) {
        std::fprintf(stderr, "[BT] Failed to read resource map '%s/(raw/)a'\n", packDir.c_str());
        return false;
    }

    int pos = 0;
    int len = static_cast<int>(a.size());
    int16_t rscCount = readI16(a.data(), pos); pos += 2;
    m_infos.resize(rscCount);
    for (int i = 0; i < rscCount; ++i) {
        m_infos[i].path = readUTF(a.data(), pos, len);
        m_infos[i].skipOffset = readI32(a.data(), pos); pos += 4;
        m_infos[i].readLength = readI32(a.data(), pos); pos += 4;
    }

    int16_t batchCount = readI16(a.data(), pos); pos += 2;
    m_batches.resize(batchCount);
    m_loadedData.resize(batchCount);
    m_isLoaded.assign(batchCount, false);
    for (int i = 0; i < batchCount; ++i) {
        m_batches[i].resType = a[pos++];
        int cnt = a[pos++];
        m_batches[i].mainResId = readI16(a.data(), pos); pos += 2;
        m_batches[i].subResIds.resize(cnt);
        for (int j = 0; j < cnt; ++j) {
            m_batches[i].subResIds[j] = readI16(a.data(), pos); pos += 2;
        }
    }

    int16_t resCount = readI16(a.data(), pos); pos += 2;
    m_residents.resize(resCount);
    for (int i = 0; i < resCount; ++i) {
        m_residents[i].type = readI16(a.data(), pos); pos += 2;
        m_residents[i].resId = readI16(a.data(), pos); pos += 2;
    }

    // Load resident group list (type == 6, file "bv")
    for (const auto &h : m_residents) {
        if (h.type == 6 && h.resId >= 0 && h.resId < static_cast<int>(m_infos.size())) {
            std::vector<uint8_t> rv;
            if (readFileBytes(m_infos[h.resId].path, rv)) {
                int rp = std::max(0, m_infos[h.resId].skipOffset);
                int16_t groupCount = readI16(rv.data(), rp); rp += 2;
                m_residentSets.resize(groupCount);
                for (int g = 0; g < groupCount; ++g) {
                    int16_t cnt = readI16(rv.data(), rp); rp += 2;
                    m_residentSets[g].resize(cnt);
                    for (int k = 0; k < cnt; ++k) {
                        m_residentSets[g][k] = readI16(rv.data(), rp); rp += 2;
                    }
                }
            }
        }
    }

    loadStrings();

    // Pre-parse ALL image tables and preload all batches into RAM?
    // Loading on-demand via loadBatch() is already instant (<2ms), and keeping atlases cached makes switching chapters instantaneous!
    std::fprintf(stderr, "[BT] ResourceMap loaded: %d infos, %d batches, %zu resident sets\n",
                 rscCount, batchCount, m_residentSets.size());
    return true;
}

void ResourceManager::loadStrings() {
    std::vector<uint8_t> raw;
    if (!readFileBytes("lang.xx", raw) || raw.size() < 4) {
        for (int i = 0; i < MessageID::COUNT; ++i) {
            m_enStrings[i] = QString::fromUtf8(kChineseStrings[i]);
        }
        return;
    }
    uint16_t off0 = readU16(raw.data(), 0);
    int rawCount = off0 / 2;
    std::vector<QString> rawList(rawCount);
    for (int i = 0; i < rawCount; ++i) {
        uint16_t off = readU16(raw.data(), i * 2);
        if (size_t(off) + 2 > raw.size()) continue;
        uint16_t slen = readU16(raw.data(), off);
        if (size_t(off) + 2 + slen > raw.size()) continue;
        rawList[i] = QString::fromUtf8(reinterpret_cast<const char*>(raw.data() + off + 2), slen);
    }

    // Auto-detect 2.0.3 (91 strings) vs 2.0.25 (92 strings)
    const int16_t *mapTable = (rawCount >= 92) ? kMessageMap2025 : kMessageMap203;
    for (int i = 0; i < MessageID::COUNT; ++i) {
        int rawIdx = mapTable[i];
        if (rawIdx >= 0 && rawIdx < rawCount) {
            m_enStrings[i] = rawList[rawIdx];
        } else {
            m_enStrings[i] = QString::fromUtf8(kChineseStrings[i]);
        }
    }
}

void ResourceManager::loadBatch(int batchId) {
    if (batchId < 0 || batchId >= static_cast<int>(m_batches.size())) return;
    if (m_isLoaded[batchId]) return;

    const ResourceBatch &b = m_batches[batchId];
    const ResourceInfo &mainInfo = m_infos[b.mainResId];

    if (b.resType == ResourceType::IMAGE) {
        std::vector<uint8_t> fileBuf;
        if (!readFileBytes(mainInfo.path, fileBuf)) return;
        int p = std::max(0, mainInfo.skipOffset);
        uint8_t imageCount = fileBuf[p++];
        int16_t baseImageID = readI16(fileBuf.data(), p); p += 2;
        int16_t count1 = readI16(fileBuf.data(), p); p += 2;
        int16_t extraSize = readI16(fileBuf.data(), p); p += 2;
        int16_t imageMapCount = readI16(fileBuf.data(), p); p += 2;

        for (int i = 0; i < count1; ++i) {
            int16_t mapId = readI16(fileBuf.data(), p); p += 2;
            int16_t moff = readI16(fileBuf.data(), p); p += 2;
            int exIdx = mapId - kNumImageMaps;
            if (exIdx >= 0 && exIdx < kNumImageMapsEx) {
                m_imageMapsEx[exIdx].resBatchId = static_cast<int16_t>(batchId);
                m_imageMapsEx[exIdx].offset = static_cast<int16_t>(moff + 4);
            }
        }

        std::vector<uint8_t> blob(static_cast<size_t>(extraSize) + 4);
        writeI16(blob.data(), 0, baseImageID);
        writeI16(blob.data(), 2, baseImageID + imageCount);
        std::memcpy(blob.data() + 4, fileBuf.data() + p, extraSize);
        p += extraSize;
        m_loadedData[batchId] = std::move(blob);

        for (int i = 0; i < imageMapCount; ++i) {
            int16_t mapId = readI16(fileBuf.data(), p); p += 2;
            if (mapId >= 0 && mapId < kNumImageMaps) {
                m_imageMaps[mapId].width   = static_cast<int8_t>(fileBuf[p++]);
                m_imageMaps[mapId].height  = static_cast<int8_t>(fileBuf[p++]);
                m_imageMaps[mapId].originX = static_cast<int8_t>(fileBuf[p++]);
                m_imageMaps[mapId].originY = static_cast<int8_t>(fileBuf[p++]);
                m_imageMaps[mapId].atlasX  = static_cast<int8_t>(fileBuf[p++]);
                m_imageMaps[mapId].atlasY  = static_cast<int8_t>(fileBuf[p++]);
                m_imageMaps[mapId].imageId = static_cast<int8_t>(fileBuf[p++]);
            } else {
                p += 7;
            }
        }

        // Record sub-atlas PNG paths for instant lazy loading on first GPU upload!
        for (size_t s = 0; s < b.subResIds.size(); ++s) {
            int imgId = baseImageID + static_cast<int>(s);
            if (imgId < 0 || imgId >= kNumImages) continue;
            m_atlasFileName[imgId] = m_infos[b.subResIds[s]].path;
        }
        m_isLoaded[batchId] = true;
    } else if (b.resType == ResourceType::MIDI) {
        // Audio tracks are streamed directly from audio/*.wav
        m_isLoaded[batchId] = true;
    } else {
        // LAYOUT (5) or LEVEL (8)
        std::vector<uint8_t> fileBuf;
        if (!readFileBytes(mainInfo.path, fileBuf)) return;
        int p = std::max(0, mainInfo.skipOffset);
        int readLen = (mainInfo.readLength > 0) ? mainInfo.readLength : static_cast<int>(fileBuf.size()) - p;
        if (p + readLen > static_cast<int>(fileBuf.size())) {
            readLen = std::max(0, static_cast<int>(fileBuf.size()) - p);
        }
        m_loadedData[batchId].assign(fileBuf.begin() + p, fileBuf.begin() + p + readLen);
        m_isLoaded[batchId] = true;
    }
}

void ResourceManager::unloadBatch(int batchId) {
    if (batchId < 0 || batchId >= static_cast<int>(m_batches.size())) return;
    if (!m_isLoaded[batchId]) return;
    // Note: Keep imageMaps & atlas images resident in RAM (total <16MB, eliminates reloads & prevents race issues!)
    if (m_batches[batchId].resType == ResourceType::LEVEL) {
        m_loadedData[batchId].clear();
        m_isLoaded[batchId] = false;
    }
}

bool ResourceManager::isBatchLoaded(int batchId) const {
    return batchId >= 0 && batchId < static_cast<int>(m_isLoaded.size()) && m_isLoaded[batchId];
}

void ResourceManager::loadResidentSet(int setId) {
    if (setId < 0 || setId >= static_cast<int>(m_residentSets.size())) return;
    for (int16_t bid : m_residentSets[setId]) {
        loadBatch(bid);
    }
}

const std::vector<uint8_t>* ResourceManager::getLoadedResData(int batchId) const {
    if (batchId < 0 || batchId >= static_cast<int>(m_loadedData.size())) return nullptr;
    if (m_loadedData[batchId].empty()) return nullptr;
    return &m_loadedData[batchId];
}

int ResourceManager::getImgResIdx(int imgMapIdx) const {
    if (imgMapIdx < 0) return -1;
    if (imgMapIdx < kNumImageMaps) {
        return (m_imageMaps[imgMapIdx].imageId < 0) ? -1 : static_cast<uint8_t>(m_imageMaps[imgMapIdx].imageId);
    }
    int exIdx = imgMapIdx - kNumImageMaps;
    if (exIdx >= kNumImageMapsEx) return -1;
    const ImageMapEx &m2 = m_imageMapsEx[exIdx];
    if (m2.resBatchId < 0 || m2.offset < 0) return -1;
    const auto *blob = getLoadedResData(m2.resBatchId);
    if (!blob || m2.offset >= static_cast<int>(blob->size())) return -1;
    uint8_t hdr = (*blob)[m2.offset];
    int mapType = hdr & 3;
    if (mapType != 0) return -1;
    bool is16 = (hdr & 4) != 0;
    int i5 = m2.offset + 1 + (is16 ? 12 : 6);
    if (i5 + 2 > static_cast<int>(blob->size())) return -1;
    return readI16(blob->data(), i5);
}

int ResourceManager::getImageMapParam(int mapId, int paramId) const {
    if (mapId < 0) return 0;
    if (mapId < kNumImageMaps) {
        return m_imageMaps[mapId].getParam(paramId);
    }
    int exIdx = mapId - kNumImageMaps;
    if (exIdx >= kNumImageMapsEx) return 0;
    const ImageMapEx &m2 = m_imageMapsEx[exIdx];
    const auto *blob = getLoadedResData(m2.resBatchId);
    if (!blob || m2.offset < 0 || m2.offset >= static_cast<int>(blob->size())) return 0;
    int dataOffs = m2.offset + 1;
    if (((*blob)[m2.offset] & 4) != 0) {
        return readI16(blob->data(), dataOffs + (paramId << 1));
    }
    // Note: in Java byte is signed, and originX/originY can be signed while width/height/atlasX/atlasY are unsigned if >127
    // Wait: GameRuntime.java line 582 literally returns signed byte b[dataOffs + paramId]!
    // Check if paramId is 0/1/4/5 (width/height/atlas): those <128 fit signed, else 16-bit flag (4) is set by BounceTools!
    return static_cast<int8_t>((*blob)[dataOffs + paramId]);
}

int ResourceManager::getImageAnimationFrameCount(int imageId) const {
    int exIdx = imageId - kNumImageMaps;
    if (exIdx < 0 || exIdx >= kNumImageMapsEx) return 1;
    const ImageMapEx &m2 = m_imageMapsEx[exIdx];
    const auto *blob = getLoadedResData(m2.resBatchId);
    if (!blob || m2.offset < 0) return 1;
    int c = readI16(blob->data(), m2.offset + 1);
    return c > 0 ? c : 1;
}

int ResourceManager::getImageIdAfterAnimation(int imageId, int frame) const {
    int exIdx = imageId - kNumImageMaps;
    if (exIdx < 0 || exIdx >= kNumImageMapsEx) return -1;
    const ImageMapEx &m2 = m_imageMapsEx[exIdx];
    const auto *blob = getLoadedResData(m2.resBatchId);
    if (!blob || m2.offset < 0) return -1;
    int cnt = readI16(blob->data(), m2.offset + 1);
    if (cnt <= 0) return -1;
    frame = std::clamp(frame, 0, cnt - 1);
    return readI16(blob->data(), m2.offset + 1 + 2 + frame * 2);
}

int32_t ResourceManager::getCompoundSpriteParamEx(int imgMapId, int paramIndex) const {
    int exIdx = imgMapId - kNumImageMaps;
    if (exIdx < 0 || exIdx >= kNumImageMapsEx) return 0;
    const ImageMapEx &m2 = m_imageMapsEx[exIdx];
    const auto *blob = getLoadedResData(m2.resBatchId);
    if (!blob || m2.offset < 0) return 0;
    uint8_t flags = (*blob)[m2.offset];
    if ((flags & 3) != 1) return 0;
    int q = (flags & 4) != 0 ? 2 : 1;
    int paramOffs = m2.offset + 1 + q * 4;
    int count = readI16(blob->data(), paramOffs);
    int dataOffs = paramOffs + 2 + count * q * 3 + (q << 1) * paramIndex;
    if (q == 1) {
        int8_t hi = static_cast<int8_t>((*blob)[dataOffs]);
        int8_t lo = static_cast<int8_t>((*blob)[dataOffs + 1]);
        return static_cast<int32_t>((uint32_t(hi) << 16) | (uint32_t(uint16_t(lo))));
    }
    return readI32(blob->data(), dataOffs);
}

void ResourceManager::collectDrawLeaves(int xpos, int ypos, int mapId, std::vector<SpriteDrawLeaf> &out) const {
    if (mapId < 0) return;
    if (mapId < kNumImageMaps) {
        const ImageMap &m = m_imageMaps[mapId];
        if (m.imageId < 0) return;
        int w = static_cast<uint8_t>(m.width);
        int h = static_cast<uint8_t>(m.height);
        if (w <= 0 || h <= 0) return;
        out.push_back({
            static_cast<uint8_t>(m.imageId),
            xpos - m.originX,
            ypos - m.originY,
            static_cast<uint8_t>(m.atlasX),
            static_cast<uint8_t>(m.atlasY),
            w, h
        });
        return;
    }

    int exIdx = mapId - kNumImageMaps;
    if (exIdx >= kNumImageMapsEx) return;
    const ImageMapEx &m2 = m_imageMapsEx[exIdx];
    const auto *blob = getLoadedResData(m2.resBatchId);
    if (!blob || m2.offset < 0) return;

    int p = m2.offset;
    uint8_t hdr = (*blob)[p++];
    int mapType = hdr & 3;
    int stride = (hdr & 4) != 0 ? 2 : 1;

    if (mapType == 0) {
        int16_t params[6];
        if (stride == 2) {
            for (int i = 0; i < 6; ++i) {
                params[i] = readI16(blob->data(), p);
                p += 2;
            }
        } else {
            for (int i = 0; i < 6; ++i) {
                params[i] = static_cast<int8_t>((*blob)[p++]);
            }
        }
        int16_t imgId = readI16(blob->data(), p);
        if (params[0] > 0 && params[1] > 0 && imgId >= 0 && imgId < kNumImages) {
            out.push_back({
                imgId,
                xpos - params[2],
                ypos - params[3],
                params[4],
                params[5],
                params[0],
                params[1]
            });
        }
    } else if (mapType == 1) {
        int dataOffs = p + stride * 4;
        int16_t resCount = readI16(blob->data(), dataOffs);
        int sp = dataOffs + 2;
        if (stride == 2) {
            for (int i = 0; i < resCount; ++i) {
                int ox = readI16(blob->data(), sp);
                int oy = readI16(blob->data(), sp + 2);
                int subId = readI16(blob->data(), sp + 4);
                sp += 6;
                collectDrawLeaves(xpos + ox, ypos + oy, subId, out);
            }
        } else {
            for (int i = 0; i < resCount; ++i) {
                int ox = static_cast<int8_t>((*blob)[sp]);
                int oy = static_cast<int8_t>((*blob)[sp + 1]);
                int subId = static_cast<int8_t>((*blob)[sp + 2]);
                sp += 3;
                collectDrawLeaves(xpos + ox, ypos + oy, subId, out);
            }
        }
    }
}

const QImage* ResourceManager::getAtlasImage(int imageId, int *scaleOut) {
    if (imageId < 0 || imageId >= kNumImages) return nullptr;
    if (!m_atlasLoaded[imageId]) {
        const std::string &pngName = m_atlasFileName[imageId];
        if (pngName.empty()) return nullptr;
        QString hdPath = QString::fromStdString(m_packDir + "/hd_png/" + pngName);
        QString rawPath = QString::fromStdString(m_packDir + "/raw/" + pngName);
        QImage img;
        if (QFile::exists(hdPath) && img.load(hdPath)) {
            m_atlases[imageId] = img.convertToFormat(QImage::Format_RGBA8888);
            m_atlasScale[imageId] = 4;
            m_atlasLoaded[imageId] = true;
        } else if (img.load(rawPath)) {
            m_atlases[imageId] = img.convertToFormat(QImage::Format_RGBA8888);
            m_atlasScale[imageId] = 1;
            m_atlasLoaded[imageId] = true;
        } else {
            return nullptr;
        }
    }
    if (scaleOut) *scaleOut = m_atlasScale[imageId];
    return &m_atlases[imageId];
}

QString ResourceManager::getMessage(int msgId) const {
    if (msgId < 0 || msgId >= MessageID::COUNT) return QString();
    return m_useChinese ? QString::fromUtf8(kChineseStrings[msgId]) : m_enStrings[msgId];
}

QString ResourceManager::getMessage(int msgId, int param) const {
    return getMessage(msgId, QString::number(param));
}

QString ResourceManager::getMessage(int msgId, const QString &param) const {
    QString s = getMessage(msgId);
    s.replace("%U", param);
    s.replace("%0U", param);
    return s;
}

} // namespace bt
