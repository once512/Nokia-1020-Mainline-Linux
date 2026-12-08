#include "bt_ui.h"
#include "bt_game.h"

#include <algorithm>
#include <cmath>

namespace bt {

namespace {

constexpr int kElemFlagMasks[9] = {3, 12, 48, 64, 128, 256, 1536, 2048, 4096};
constexpr int32_t kDefaultElemAttrs[16] = {
    -1, 7304, -1, -1, 1, 1, 1, 1,
    0xFFFFFF, 0, 0, 0x666666, 0, 0, 0x666666, 0xAA7700
};

constexpr int kLayoutFlagMasks[6] = {3, 12, 16, 32, 64, 128};
constexpr int32_t kDefaultLayoutAttrs[23] = {
    -1, 8, 2, 2, 2, 0, 0, -1, -1, -1, 20, 12, 12, 2, 6, 1,
    0x440000, 0x5E2601, 68, 0xA0A0A0, 0, 0x990000, 0
};

inline bool isCjkBreakable(QChar ch) {
    uint16_t u = ch.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF) ||
           (u >= 0xF900 && u <= 0xFAFF) ||
           (u >= 0x3000 && u <= 0x303F) ||
           (u >= 0xFF00 && u <= 0xFFEF);
}

inline bool isNoLineStartPunct(QChar ch) {
    uint16_t u = ch.unicode();
    return u == 0x3002 || u == 0xFF0C || u == 0xFF01 || u == 0xFF1F ||
           u == 0x3001 || u == 0xFF1A || u == 0xFF1B || u == 0xFF09 ||
           u == 0x300B || u == 0x300D || u == 0x300F || u == 0x3011 ||
           u == 0x201D || u == 0x2019 || u == '.' || u == ',' || u == '!' || u == '?';
}

} // namespace

// ============================================================================
// TextLabel
// ============================================================================

TextLabel::TextLabel(const QString &text, int maxWidth, int fontId, int flags, int iconImageId) {
    m_flags = flags;
    rawText = text;
    m_fontId = fontId;
    switch (m_flags & 3) {
        case 0: m_shadowType = 1; break;
        case 1: m_shadowType = 2; break;
        case 2: m_shadowType = 3; break;
        default: m_shadowType = 1; break;
    }

    if (iconImageId >= 0 && gGame) {
        m_iconImageId = iconImageId;
        m_iconWidth = gGame->res.getImageMapParam(iconImageId, ImageMapParam::WIDTH) + kIconGap;
        m_iconHeight = gGame->res.getImageMapParam(iconImageId, ImageMapParam::HEIGHT);
    } else {
        m_iconImageId = -1;
        m_iconWidth = 0;
        m_iconHeight = 0;
    }

    m_iconBeside = (maxWidth > m_iconWidth) && ((m_flags & 128) != 0) && ((m_flags & 48) != 32);
    bool dynamicWidth = (m_flags & 256) != 0;

    int fontH = gGame ? gGame->renderer.getFontHeight(m_fontId) : 15;
    auto measure = [&](const QString &s) -> int {
        return gGame ? gGame->renderer.getStrRenderWidth(m_fontId, s) : s.length() * 8;
    };

    m_lines.clear();
    m_linesBesideIcon = 0;
    m_maxBesideWidth = m_iconWidth;
    int maxLineW = 0;

    const int len = rawText.length();
    int pos = 0;

    while (pos < len) {
        bool beside = m_iconBeside && (fontH * static_cast<int>(m_lines.size()) < m_iconHeight);
        int availW = beside ? (maxWidth - m_iconWidth) : maxWidth;
        if (availW < 12) availW = 12;
        if (beside) m_linesBesideIcon++;

        if (rawText[pos] == '\n') {
            m_lines.push_back(QString());
            pos++;
            continue;
        }

        // Greedy CJK + Latin word wrapper matching original line-break semantics
        int lineStart = pos;
        int bestEnd = lineStart;
        int cur = lineStart;

        if (maxWidth >= 1000000) {
            // Single-line unbounded title (e.g. setTitle passes INT_MAX)
            int nl = rawText.indexOf('\n', pos);
            bestEnd = (nl >= 0) ? nl : len;
            pos = bestEnd;
        } else {
            int lastBreakEnd = -1;
            int lastNextPos = -1;
            while (cur < len) {
                QChar c = rawText[cur];
                if (c == '\n') {
                    QString sub = rawText.mid(lineStart, cur - lineStart);
                    if (measure(sub) <= availW || lastBreakEnd < 0) {
                        bestEnd = cur;
                        pos = cur;
                    } else {
                        bestEnd = lastBreakEnd;
                        pos = lastNextPos;
                    }
                    break;
                }

                // Determine candidate token end
                int tokEnd = cur + 1;
                if (isCjkBreakable(c)) {
                    // Attach trailing closing punctuation to this character if possible
                    while (tokEnd < len && isNoLineStartPunct(rawText[tokEnd])) {
                        tokEnd++;
                    }
                } else if (c == ' ') {
                    tokEnd = cur + 1;
                } else if (c == '-') {
                    tokEnd = cur + 1;
                } else {
                    while (tokEnd < len) {
                        QChar nc = rawText[tokEnd];
                        if (nc == '\n' || nc == ' ' || nc == '-' || isCjkBreakable(nc)) {
                            if (nc == '-') tokEnd++;
                            break;
                        }
                        tokEnd++;
                    }
                }

                // Trim trailing spaces for width measurement
                int trimmedEnd = tokEnd;
                while (trimmedEnd > lineStart && rawText[trimmedEnd - 1] == ' ') trimmedEnd--;
                int w = measure(rawText.mid(lineStart, trimmedEnd - lineStart));
                if (w <= availW) {
                    bestEnd = trimmedEnd;
                    lastBreakEnd = trimmedEnd;
                    int np = tokEnd;
                    while (np < len && rawText[np] == ' ') np++;
                    lastNextPos = np;
                    cur = np;
                    if (cur >= len) {
                        pos = len;
                        break;
                    }
                } else {
                    if (lastBreakEnd >= 0) {
                        bestEnd = lastBreakEnd;
                        pos = lastNextPos;
                    } else {
                        // Single long word exceeds availW: split character-by-character
                        int splitEnd = lineStart + 1;
                        while (splitEnd < len && rawText[splitEnd] != '\n' &&
                               measure(rawText.mid(lineStart, splitEnd - lineStart + 1)) <= availW) {
                            splitEnd++;
                        }
                        bestEnd = splitEnd;
                        pos = splitEnd;
                    }
                    break;
                }
            }
        }

        QString lineStr = rawText.mid(lineStart, bestEnd - lineStart);
        int lw = measure(lineStr);
        if (beside) {
            m_maxBesideWidth = std::max(m_maxBesideWidth, lw + m_iconWidth);
            maxLineW = std::max(maxLineW, lw + m_iconWidth);
        } else {
            maxLineW = std::max(maxLineW, lw);
        }
        m_lines.push_back(lineStr);

        if (pos < len && rawText[pos] == '\n') {
            pos++;
        }
        // Safety guard against stall
        if (pos == lineStart) {
            pos++;
        }
    }

    textBlockWidth = dynamicWidth ? std::max(maxLineW, m_iconWidth) : maxWidth;
    if (m_iconBeside) {
        textBlockHeight = std::max(static_cast<int>(m_lines.size()) * fontH, m_iconHeight);
    } else {
        textBlockHeight = static_cast<int>(m_lines.size()) * fontH + m_iconHeight;
    }
}

void TextLabel::draw(HdRenderer &r, int startX, int startY, uint32_t textColor, uint32_t shadowColor) const {
    r.setTextStyle(m_fontId, m_shadowType);
    r.setTextColor(0, textColor);
    r.setTextColor(1, shadowColor);

    int iconXOffset = 0;
    int iconAnchor = Gfx::TOP | Gfx::LEFT;
    if ((m_flags & 48) == 32) {
        iconXOffset = textBlockWidth / 2;
        iconAnchor = Gfx::HCENTER | Gfx::TOP;
    } else {
        int pad = ((m_flags & 12) == 8) ? (textBlockWidth - m_maxBesideWidth) / 2 : 0;
        if ((m_flags & 48) == 0) {
            iconAnchor = Gfx::TOP | Gfx::LEFT;
            iconXOffset = pad;
        } else {
            iconXOffset = textBlockWidth - pad;
            iconAnchor = Gfx::TOP | Gfx::RIGHT;
        }
    }

    bool iconLeft = (m_flags & 48) == 0;
    int anchorBeside = Gfx::TOP | Gfx::LEFT;
    int anchorNormal = Gfx::TOP | Gfx::LEFT;
    int xNormal = 0;
    int xBeside = 0;

    switch (m_flags & 12) {
        case 0:
            anchorNormal = Gfx::TOP | Gfx::LEFT;
            anchorBeside = Gfx::TOP | Gfx::LEFT;
            xNormal = 0;
            xBeside = iconLeft ? m_iconWidth : 0;
            break;
        case 4:
            anchorNormal = Gfx::TOP | Gfx::RIGHT;
            anchorBeside = Gfx::TOP | Gfx::RIGHT;
            xNormal = textBlockWidth;
            xBeside = iconLeft ? textBlockWidth : (textBlockWidth - m_iconWidth);
            break;
        case 8:
            anchorNormal = Gfx::TOP | Gfx::HCENTER;
            xNormal = textBlockWidth / 2;
            if (!iconLeft) {
                anchorBeside = Gfx::TOP | Gfx::RIGHT;
                xBeside = (textBlockWidth - ((textBlockWidth - m_maxBesideWidth) / 2)) - m_iconWidth;
            } else {
                anchorBeside = Gfx::TOP | Gfx::LEFT;
                xBeside = ((textBlockWidth - m_maxBesideWidth) / 2) + m_iconWidth;
            }
            break;
        default:
            break;
    }

    if (m_iconImageId >= 0) {
        r.drawImageResAnchored(float(startX + iconXOffset), float(startY), m_iconImageId, iconAnchor);
    }
    int curY = m_iconBeside ? startY : (startY + m_iconHeight);
    int fontH = r.getFontHeight(m_fontId);
    for (size_t i = 0; i < m_lines.size(); ++i) {
        if (!m_lines[i].isEmpty()) {
            if (static_cast<int>(i) < m_linesBesideIcon) {
                r.drawText(m_lines[i], float(startX + xBeside), float(curY), anchorBeside);
            } else {
                r.drawText(m_lines[i], float(startX + xNormal), float(curY), anchorNormal);
            }
        }
        curY += fontH;
    }
}

// ============================================================================
// UIElement
// ============================================================================

UIElement::UIElement(const QString &str, int iconImageId, UILayout *parent, int act)
    : parentUI(parent), action(act) {
    setText(str, iconImageId);
}

int UIElement::getAttribute(int aid) const {
    if (UILayout::attributeExists(aid, m_attributes) || parentUI == nullptr) {
        return UILayout::readAttribute(aid, m_attributes, 1);
    }
    return UILayout::readAttribute(aid, parentUI->elemDefaultAttributes, 1);
}

void UIElement::setAttribute(int aid, int value) {
    UILayout::writeAttribute(aid, value, m_attributes, 1);
}

uint32_t UIElement::getColor(bool selected) const {
    int aid = isEnabled
        ? (selected ? FONT_TEXT_COLOR_SELECTED : FONT_TEXT_COLOR)
        : (selected ? FONT_TEXT_COLOR_SELECTED_DISABLED : FONT_TEXT_COLOR_DISABLED);
    return static_cast<uint32_t>(getAttribute(aid)) & 0x00FFFFFFu;
}

void UIElement::setText(const QString &str, int iconImageId) {
    int availW = getWidth() - (getAttribute(MARGIN_LEFT) + getAttribute(MARGIN_RIGHT));
    int flags = 0;
    for (int f = 0; f <= INHERIT_WIDTH; ++f) {
        flags |= getAttribute(f);
    }
    label = std::make_unique<TextLabel>(str, availW, getAttribute(FONT), flags, iconImageId);
}

int UIElement::getWidth() const {
    if (getAttribute(AUTO_WIDTH) == AUTO_WIDTH_BIT) {
        if (label) {
            int bw = label->rawText.isEmpty() ? (label->textBlockWidth - TextLabel::kIconGap) : label->textBlockWidth;
            return bw + getAttribute(MARGIN_LEFT) + getAttribute(MARGIN_RIGHT);
        }
        if (parentUI) return parentUI->getFocusWidth();
    } else if (getAttribute(INHERIT_WIDTH) != INHERIT_WIDTH_BIT) {
        return getAttribute(FIXED_WIDTH);
    } else if (parentUI) {
        return parentUI->getFocusWidth();
    }
    return 0;
}

int UIElement::getHeight() const {
    return (label ? label->textBlockHeight : 0) + getAttribute(MARGIN_TOP) + getAttribute(MARGIN_BOTTOM);
}

// ============================================================================
// UILayout
// ============================================================================

bool UILayout::attributeExists(int aid, const std::vector<int32_t> &arr) {
    return !arr.empty() && ((arr[0] & (1 << aid)) != 0);
}

int UILayout::readAttribute(int aid, const std::vector<int32_t> &arr, int type) {
    const int *masks = (type == 1) ? kElemFlagMasks : kLayoutFlagMasks;
    int flagCount = (type == 1) ? 9 : 6;
    const int32_t *defArr = (type == 1) ? kDefaultElemAttrs : kDefaultLayoutAttrs;
    int defSize = (type == 1) ? 16 : 23;

    bool useCustom = attributeExists(aid, arr);
    if (aid >= flagCount) {
        int idx = (aid + 2) - flagCount;
        if (useCustom && idx < static_cast<int>(arr.size())) return arr[idx];
        return (idx < defSize) ? defArr[idx] : 0;
    }
    int32_t bits = (useCustom && arr.size() > 1) ? arr[1] : defArr[1];
    return masks[aid] & bits;
}

void UILayout::writeAttribute(int aid, int value, std::vector<int32_t> &arr, int type) {
    int needSize = (type == 1) ? 16 : 23;
    const int *masks = (type == 1) ? kElemFlagMasks : kLayoutFlagMasks;
    int flagCount = (type == 1) ? 9 : 6;

    if (static_cast<int>(arr.size()) < needSize) {
        arr.resize(needSize, 0);
    }
    arr[0] |= (1 << aid);
    if (aid < flagCount) {
        arr[1] &= ~masks[aid];
        arr[1] |= (masks[aid] & value);
    } else {
        arr[(aid + 2) - flagCount] = value;
    }
}

int UILayout::getAttribute(int aid) const {
    return readAttribute(aid, layoutAttributes, 2);
}

void UILayout::setElemDefaultAttribute(int aid, int value) {
    writeAttribute(aid, value, elemDefaultAttributes, 1);
}

void UILayout::setAttribute(int aid, int value) {
    writeAttribute(aid, value, layoutAttributes, 2);
}

void UILayout::addElement(std::unique_ptr<UIElement> option) {
    int idx = static_cast<int>(m_elements.size());
    option->parentUI = this;
    m_elements.push_back(std::move(option));
    if (m_selectedElemIdx == -1 && isElemInFocus(idx)) {
        setSelectedOption(idx);
    }
}

void UILayout::clear() {
    m_elements.clear();
    m_focusStartY = 0;
    m_selectedElemIdx = -1;
    itemHits.clear();
    scrollUpHit = {};
    scrollDownHit = {};
    contentPaneHit = {};
}

void UILayout::resetAttributes() {
    layoutAttributes.clear();
    elemDefaultAttributes.clear();
}

UIElement *UILayout::getSelectedElement() const {
    if (m_selectedElemIdx < 0 || m_selectedElemIdx >= static_cast<int>(m_elements.size())) return nullptr;
    UIElement *e = m_elements[m_selectedElemIdx].get();
    return (e && e->isEnabled) ? e : nullptr;
}

void UILayout::setSelectedOption(int elemIdx) {
    if (elemIdx >= static_cast<int>(m_elements.size())) {
        elemIdx = static_cast<int>(m_elements.size()) - 1;
    }
    if (elemIdx != m_selectedElemIdx) {
        if (elemIdx == -1 || (elemIdx >= 0 && m_elements[elemIdx]->hasAction())) {
            m_selectedElemIdx = elemIdx;
            if (m_selectedElemIdx != -1) {
                int startY = getElemStartY(m_selectedElemIdx);
                int endY = startY + m_elements[m_selectedElemIdx]->getHeight();
                int fh = getFocusHeight();
                if (startY < m_focusStartY) {
                    m_focusStartY = startY;
                } else if (endY > m_focusStartY + fh) {
                    m_focusStartY = endY - fh;
                }
            }
        }
    }
}

bool UILayout::isElemInFocus(int elemIdx) const {
    if (elemIdx < 0 || elemIdx >= static_cast<int>(m_elements.size())) return false;
    int startY = getElemStartY(elemIdx);
    return startY >= m_focusStartY && (startY + m_elements[elemIdx]->getHeight()) <= m_focusStartY + getFocusHeight();
}

int UILayout::getElemStartY(int elemIdx) const {
    int totalH = 0;
    int spacing = getAttribute(VERTICAL_SPACING);
    for (int i = 0; i < elemIdx && i < static_cast<int>(m_elements.size()); ++i) {
        totalH += m_elements[i]->getHeight() + spacing;
    }
    return totalH;
}

int UILayout::getElemXAnchor(const UIElement &elem, int parentWidth) {
    int anchor = elem.getAttribute(UIElement::ANCHOR_H);
    if (anchor == 512) return parentWidth - elem.getWidth();
    if (anchor == 1024) return (parentWidth - elem.getWidth()) >> 1;
    return 0;
}

int UILayout::getLayoutVDim(int i) const {
    switch (i) {
        case 1: { // max content Y
            int maxY = gGame ? (gGame->currentHeight - gGame->getSoftkeyBarHeight()) : 300;
            if (getAttribute(PACKED_HEIGHT) == PACKED_HEIGHT_BIT) {
                return std::min(getLayoutVDim(2) + getTotalHeight() + getAttribute(MARGIN_TOP) + getAttribute(MARGIN_BOTTOM), maxY);
            }
            int c = getAttribute(FIXED_HEIGHT);
            return c <= 0 ? maxY : c;
        }
        case 2: { // min content Y (title bar height)
            int titleH = m_titleLabel ? m_titleLabel->textBlockHeight : 0;
            int imgH = (m_titleImageId != -1 && gGame)
                ? gGame->res.getImageMapParam(m_titleImageId, ImageMapParam::HEIGHT) : 0;
            return std::max(titleH, imgH) + getAttribute(TITLE_PADDING_TOP) + getAttribute(TITLE_PADDING_BOTTOM);
        }
        case 4:
            return getLayoutVDim(1) - getLayoutVDim(2);
        case 5:
            return (getLayoutVDim(4) - getAttribute(MARGIN_TOP)) - getAttribute(MARGIN_BOTTOM);
        case 6:
            return (gGame ? gGame->res.getImageMapParam(151, ImageMapParam::HEIGHT) : 8) + 1;
        case 7:
            return (gGame ? gGame->res.getImageMapParam(150, ImageMapParam::HEIGHT) : 8) + 1;
        default:
            return 0;
    }
}

int UILayout::getLayoutHDim() const {
    int c = getAttribute(FIXED_WIDTH);
    if (c > 0) return c;
    return gGame ? gGame->currentWidth : HdRenderer::kLogicalW;
}

int UILayout::getTotalHeight() const {
    if (m_elements.empty()) return 0;
    return m_elements.back()->getHeight() + getElemStartY(static_cast<int>(m_elements.size()) - 1);
}

int UILayout::getFocusWidth() const {
    return (getLayoutHDim() - getAttribute(MARGIN_LEFT)) - getAttribute(MARGIN_RIGHT);
}

int UILayout::getFocusHeight() const {
    int b = getLayoutVDim(5);
    return (getTotalHeight() > b) ? (b - getLayoutVDim(6) - getLayoutVDim(7)) : b;
}

void UILayout::changeSoftkey(int softkey, const QString &text, int type, bool hasText) {
    if (softkey < 0 || softkey >= 3) return;
    if ((m_softkeyActions[softkey] & 0xFFFF) == 0xFFFF || true) {
        m_softkeyTexts[softkey] = text;
        m_softkeyHasText[softkey] = hasText;
        m_softkeyTypes[softkey] = type;
    }
}

void UILayout::setSoftkey(int softkey, const QString &buttonText, int type, int action, bool /*z*/) {
    if (softkey < 0 || softkey >= 3) return;
    m_softkeyActions[softkey] = 0x110000 | (action & 0xFFFF);
    m_softkeyTexts[softkey] = buttonText;
    m_softkeyHasText[softkey] = true;
    m_softkeyTypes[softkey] = type;
}

void UILayout::disableSoftkey(int buttonIdx) {
    if (buttonIdx < 0 || buttonIdx >= 3) return;
    m_softkeyActions[buttonIdx] = 0;
    m_softkeyTexts[buttonIdx].clear();
    m_softkeyHasText[buttonIdx] = false;
    m_softkeyTypes[buttonIdx] = 0;
}

void UILayout::setupSoftkeys() {
    if (!gGame) return;
    for (int i = 0; i < 3; ++i) {
        bool isSelAction = static_cast<int16_t>(m_softkeyActions[i] & 0xFFFF) == -2;
        UIElement *sel = getSelectedElement();
        if ((m_softkeyActions[i] & 0xFFFF) == 0 ||
            (m_softkeyActions[i] & 0x100000) == 0 ||
            !m_softkeyHasText[i] ||
            (isSelAction && sel == nullptr)) {
            gGame->setSoftkey(i, QString(), 0, false);
        } else {
            gGame->setSoftkey(i, m_softkeyTexts[i], m_softkeyTypes[i], true);
        }
    }
}

void UILayout::setTitle(const QString &str, int bgImage, int /*flags*/) {
    if (str.isEmpty()) {
        m_titleLabel.reset();
    } else {
        m_titleLabel = std::make_unique<TextLabel>(
            str, 10000000, getAttribute(FONT), getAttribute(ELEMENT_ALIGNMENT) | 256, -1);
    }
    m_titleImageId = bgImage;
    m_titleXScroll = 0;
    m_titleAnimTimer = 0;
    m_titleScrollDirection = 1;
}

void UILayout::updateTitleScroll() {
    if (!m_titleLabel || !gGame) return;
    int titleImgW = (m_titleImageId != -1) ? gGame->res.getImageMapParam(m_titleImageId, ImageMapParam::WIDTH) : 0;
    int c = getLayoutHDim() - (getAttribute(TITLE_PADDING_SIDE) << 1);
    int avail = (getAttribute(TITLE_ALIGNMENT) != 8) ? (c - titleImgW) : c;
    if (avail < m_titleLabel->textBlockWidth) {
        if (m_titleAnimTimer >= 3000) {
            if (m_titleScrollDirection > 0) {
                m_titleXScroll = ((m_titleAnimTimer - 3000) * 20) / 1000;
                if (m_titleXScroll > m_titleLabel->textBlockWidth - avail) {
                    m_titleXScroll = m_titleLabel->textBlockWidth - avail;
                    m_titleAnimTimer = 0;
                    m_titleScrollDirection = -1;
                }
            } else {
                m_titleXScroll = (m_titleLabel->textBlockWidth - avail) - (((m_titleAnimTimer - 3000) * 20) / 1000);
                if (m_titleXScroll <= 0) {
                    m_titleXScroll = 0;
                    m_titleAnimTimer = 0;
                    m_titleScrollDirection = 1;
                }
            }
        }
        m_titleAnimTimer += gGame->updateDelta;
    }
}

void UILayout::scrollByPixels(int dy) {
    int totalH = getTotalHeight();
    int fh = getFocusHeight();
    if (totalH <= fh) {
        m_focusStartY = 0;
        return;
    }
    m_focusStartY = std::clamp(m_focusStartY + dy, 0, totalH - fh);
}

bool UILayout::handleTouchTap(float lx, float ly) {
    if (!gGame) return false;
    if (scrollUpHit.contains(lx, ly)) {
        gGame->audio.playSfx(SfxType::MenuClick);
        handleKeyCode(KeyCode::UP);
        return true;
    }
    if (scrollDownHit.contains(lx, ly)) {
        gGame->audio.playSfx(SfxType::MenuClick);
        handleKeyCode(KeyCode::DOWN);
        return true;
    }
    for (const auto &h : itemHits) {
        if (h.contains(lx, ly) && h.index >= 0 && h.index < static_cast<int>(m_elements.size())) {
            UIElement *e = m_elements[h.index].get();
            if (e && e->hasAction() && e->isEnabled) {
                setSelectedOption(h.index);
                gGame->audio.playSfx(SfxType::MenuClick);
                gGame->changeScene(e->action);
                return true;
            }
        }
    }
    return false;
}

void UILayout::handleKeyCode(int keyCode) {
    if (!gGame) return;
    UIElement *selElem = getSelectedElement();
    int resultSoftkey = -1;

    switch (keyCode) {
        case KeyCode::UP: {
            if (m_elements.empty()) return;
            int target = -1;
            int blockInc = getAttribute(BLOCK_INCREMENT);
            if (m_selectedElemIdx != -1) {
                int i = m_selectedElemIdx - 1;
                while (i >= 0 && !m_elements[i]->hasAction()) i--;
                if (i != -1 && (m_elements[i]->getHeight() + getElemStartY(i) >= m_focusStartY - blockInc)) {
                    target = i;
                }
            } else {
                for (int j = 0; j < static_cast<int>(m_elements.size()); ++j) {
                    int sy = getElemStartY(j);
                    int ey = sy + m_elements[j]->getHeight();
                    if (sy >= m_focusStartY) break;
                    if (m_elements[j]->hasAction() && ey > m_focusStartY - blockInc) target = j;
                }
            }
            if (target != -1) {
                setSelectedOption(target);
                gGame->audio.playSfx(SfxType::MenuClick);
                return;
            }
            if (getAttribute(SCROLL_WRAPAROUND) == 0 || m_focusStartY > 0) {
                m_focusStartY = std::max(0, m_focusStartY - blockInc);
                if (m_selectedElemIdx != -1 && !isElemInFocus(m_selectedElemIdx)) {
                    setSelectedOption(-1);
                }
            } else {
                int d = getTotalHeight();
                m_focusStartY = (d < getLayoutVDim(5)) ? 0 : std::max(0, d - getFocusHeight());
                for (int i = static_cast<int>(m_elements.size()) - 1; i >= 0; --i) {
                    if (!isElemInFocus(i)) { setSelectedOption(-1); break; }
                    if (m_elements[i]->hasAction()) { setSelectedOption(i); break; }
                }
            }
            gGame->audio.playSfx(SfxType::MenuClick);
            return;
        }
        case KeyCode::DOWN: {
            if (m_elements.empty()) return;
            int totalH = getTotalHeight();
            int fh = getFocusHeight();
            int blockInc = getAttribute(BLOCK_INCREMENT);
            int target = -1;
            if (m_selectedElemIdx != -1) {
                int i = m_selectedElemIdx + 1;
                while (i < static_cast<int>(m_elements.size()) && !m_elements[i]->hasAction()) i++;
                if (i < static_cast<int>(m_elements.size()) && getElemStartY(i) <= m_focusStartY + fh + blockInc) {
                    target = i;
                }
            } else {
                for (int j = static_cast<int>(m_elements.size()) - 1; j >= 0; --j) {
                    int ey = getElemStartY(j) + m_elements[j]->getHeight();
                    if (ey < m_focusStartY + fh) break;
                    if (m_elements[j]->hasAction() && ey <= m_focusStartY + fh + blockInc) target = j;
                }
            }
            if (target != -1) {
                setSelectedOption(target);
                gGame->audio.playSfx(SfxType::MenuClick);
                return;
            }
            if (getAttribute(SCROLL_WRAPAROUND) == 0 || m_focusStartY < totalH - fh) {
                if (totalH <= fh) m_focusStartY = 0;
                else m_focusStartY = std::min(totalH - fh, m_focusStartY + blockInc);
                if (m_selectedElemIdx != -1 && !isElemInFocus(m_selectedElemIdx)) {
                    setSelectedOption(-1);
                }
            } else {
                m_focusStartY = 0;
                for (int j = 0; j < static_cast<int>(m_elements.size()); ++j) {
                    if (!isElemInFocus(j)) { setSelectedOption(-1); break; }
                    if (m_elements[j]->hasAction()) { setSelectedOption(j); break; }
                }
            }
            gGame->audio.playSfx(SfxType::MenuClick);
            return;
        }
        case KeyCode::SOFTKEY_RIGHT:
            resultSoftkey = SOFTKEY_RIGHT;
            break;
        case KeyCode::SOFTKEY_LEFT:
            resultSoftkey = SOFTKEY_LEFT;
            break;
        case KeyCode::SOFTKEY_MIDDLE:
            resultSoftkey = SOFTKEY_CENTER;
            break;
        default:
            return;
    }

    if (resultSoftkey >= 0 && (m_softkeyActions[resultSoftkey] & 0x10000) != 0) {
        int16_t s = static_cast<int16_t>(m_softkeyActions[resultSoftkey] & 0xFFFF);
        gGame->audio.playSfx(SfxType::MenuClick);
        if (s != -2) {
            gGame->changeScene(s);
        } else if (selElem != nullptr) {
            gGame->changeScene(selElem->action);
        }
    }
}

void UILayout::draw(HdRenderer &r) {
    if (!gGame) return;
    itemHits.clear();
    scrollUpHit = {};
    scrollDownHit = {};

    int contentH = getLayoutVDim(2);
    int lytW = getLayoutHDim();
    int lytH = getLayoutVDim(1);
    int lytX = (getAttribute(ANCHOR_CENTER) == ANCHOR_CENTER_BIT)
        ? ((gGame->currentWidth - lytW) >> 1)
        : getAttribute(OFFSET_LEFT);
    int lytY = (getAttribute(ANCHOR_CENTER) == ANCHOR_CENTER_BIT)
        ? (((gGame->currentHeight - gGame->getSoftkeyBarHeight()) - lytH) >> 1)
        : getAttribute(OFFSET_TOP);

    r.resetClip();
    if (gGame->drawUIGraphics(*this, 1, lytX, lytY, lytW, lytH)) {
        r.setColor(static_cast<uint32_t>(getAttribute(BACKGROUND_COLOR)));
        r.fillRect(float(lytX), float(lytY), float(lytW), float(lytH));
        r.setColor(static_cast<uint32_t>(getAttribute(BORDER_COLOR)));
        r.drawRect(float(lytX), float(lytY), float(lytW - 1), float(lytH - 1));
    }

    if (contentH > 0) {
        r.setClip(lytX, lytY, lytW, contentH);
        if (gGame->drawUIGraphics(*this, 2, lytX, lytY, lytW, contentH)) {
            r.setColor(static_cast<uint32_t>(getAttribute(CONTENT_PANE_COLOR)));
            r.fillRect(float(lytX), float(lytY), float(lytW), float(contentH));
        }
        r.setClip(lytX, lytY, lytW, contentH);
        if (gGame->drawUIGraphics(*this, 3, lytX, lytY, lytW, contentH)) {
            r.setClip(lytX, lytY, lytW, contentH);
            int sidePad = getAttribute(TITLE_PADDING_SIDE);
            int titleImgW = (m_titleImageId != -1) ? gGame->res.getImageMapParam(m_titleImageId, ImageMapParam::WIDTH) : 0;
            int titleTextW = m_titleLabel ? m_titleLabel->textBlockWidth : 0;
            int titleMaxW = lytW - (sidePad << 1);
            int availW = (getAttribute(TITLE_ALIGNMENT) != 8) ? (titleMaxW - titleImgW) : titleMaxW;

            if (m_titleImageId != -1) {
                int imgX = sidePad;
                switch (getAttribute(TITLE_ALIGNMENT)) {
                    case 4: imgX = (titleMaxW - titleImgW) + sidePad; break;
                    case 8: imgX = ((titleMaxW - titleImgW) >> 1) + sidePad; break;
                    default: break;
                }
                r.drawImageResAnchored(float(imgX + lytX), float(getAttribute(TITLE_PADDING_TOP) + lytY), m_titleImageId, Gfx::TOP | Gfx::LEFT);
            }
            if (m_titleLabel) {
                int textPad = sidePad;
                switch (getAttribute(TITLE_ALIGNMENT)) {
                    case 0: textPad += titleImgW; break;
                    case 4: textPad += std::max(availW - titleTextW, 0); break;
                    case 8: textPad += std::max(titleMaxW - titleTextW, 0) >> 1; break;
                    default: break;
                }
                r.setClip(lytX + sidePad - 2, lytY - 2, titleMaxW + 4, contentH + 4);
                m_titleLabel->draw(
                    r,
                    (lytX + textPad) - m_titleXScroll,
                    getAttribute(TITLE_PADDING_TOP) + lytY,
                    static_cast<uint32_t>(getAttribute(FONT_TEXT_COLOR)),
                    static_cast<uint32_t>(getAttribute(FONT_SHADOW_COLOR))
                );
            }
        }
    }

    if (getAttribute(SOFTKEY_BAR) == SOFTKEY_BAR_BIT) {
        int skbH = gGame->getSoftkeyBarHeight();
        r.resetClip();
        r.setColor(static_cast<uint32_t>(getAttribute(SOFTKEY_BAR_COLOR)));
        r.fillRect(0.0f, float(gGame->currentHeight - skbH), float(gGame->currentWidth), float(skbH));
    }

    r.setClip(lytX, lytY + contentH, lytW, lytH - contentH);
    gGame->drawUIGraphics(*this, 4, lytX, lytY + contentH, lytW, lytH - contentH);

    int contentX = lytX + getAttribute(MARGIN_LEFT);
    int contentY = lytY + contentH + getAttribute(MARGIN_TOP);
    int focusW = getFocusWidth();
    int focusH = getFocusHeight();
    int totalH = getTotalHeight();
    int paneH = getLayoutVDim(5);
    contentPaneHit = {float(contentX), float(contentY), float(focusW), float(paneH), -1, -1};

    r.setClip(contentX, contentY, focusW, paneH);
    gGame->drawUIGraphics(*this, 5, contentX, contentY, focusW, paneH);
    r.setClip(contentX, contentY, focusW, paneH);

    if (m_focusStartY > 0) {
        int upH = getLayoutVDim(6);
        r.setClip(contentX, contentY, focusW, upH);
        scrollUpHit = {float(contentX), float(contentY - 4), float(focusW), float(upH + 12), -1, -1};
        if (gGame->drawUIGraphics(*this, 6, contentX, contentY, focusW, upH)) {
            int ax = gGame->res.getImageMapParam(151, ImageMapParam::ORIGIN_X) + contentX + ((focusW - gGame->res.getImageMapParam(151, ImageMapParam::WIDTH)) >> 1);
            int ay = gGame->res.getImageMapParam(151, ImageMapParam::ORIGIN_Y) + contentY;
            r.drawImageRes(float(ax), float(ay), 151);
        }
    }

    int listTopY = (focusH < totalH) ? (contentY + getLayoutVDim(6)) : contentY;
    if (m_focusStartY < totalH - focusH) {
        int dnH = getLayoutVDim(7);
        r.setClip(contentX, listTopY + focusH, focusW, dnH);
        scrollDownHit = {float(contentX), float(listTopY + focusH - 4), float(focusW), float(dnH + 14), -1, -1};
        if (gGame->drawUIGraphics(*this, 7, contentX, listTopY + focusH, focusW, dnH)) {
            int ax = gGame->res.getImageMapParam(150, ImageMapParam::ORIGIN_X) + contentX + ((focusW - gGame->res.getImageMapParam(150, ImageMapParam::WIDTH)) >> 1);
            int ay = listTopY + focusH + 1 + gGame->res.getImageMapParam(150, ImageMapParam::ORIGIN_Y);
            r.drawImageRes(float(ax), float(ay), 150);
        }
    }

    int selIdx = m_selectedElemIdx;
    if (selIdx >= 0 && selIdx < static_cast<int>(m_elements.size()) &&
        m_elements[selIdx]->getAttribute(UIElement::SELECTION_ARROWS) == UIElement::SELECTION_ARROWS_BIT) {
        const UIElement &sel = *m_elements[selIdx];
        int lx = contentX + getElemXAnchor(sel, focusW);
        int ly = (getElemStartY(selIdx) + listTopY) - m_focusStartY;
        int lw = sel.getWidth();
        int lh = sel.getHeight();
        r.setClip(lx, ly, lw, lh);
        if (gGame->drawUIGraphics(*this, 9, lx, ly, lw, lh)) {
            r.setColor(static_cast<uint32_t>(sel.getAttribute(UIElement::SELECTION_BACKGROUND_COLOR)));
            r.fillRect(float(lx), float(ly), float(lw), float(lh));
            r.setColor(static_cast<uint32_t>(sel.getAttribute(UIElement::SELECTION_BORDER_COLOR)));
            r.drawRect(float(lx), float(ly), float(lw - 1), float(lh - 1));
        }
    }

    int oldClip[4] = {};
    for (int i = 0; i < static_cast<int>(m_elements.size()); ++i) {
        const UIElement &elem = *m_elements[i];
        int sy = getElemStartY(i);
        if (sy > m_focusStartY + focusH) break;
        int eh = elem.getHeight();
        if (sy + eh >= m_focusStartY) {
            int ex = contentX + getElemXAnchor(elem, focusW);
            int ey = listTopY + sy - m_focusStartY;
            int ew = elem.getWidth();
            if (elem.hasAction()) {
                // Generous horizontal touch target across the menu column
                itemHits.push_back({float(std::min(ex - 16, contentX)), float(ey - 2),
                                    float(std::max(ew + 32, focusW)), float(eh + 4), i, elem.action});
            }
            r.setClip(contentX, listTopY, focusW, focusH);
            r.setChildClip(ex, ey, ew, eh, oldClip);
            if (gGame->drawUIGraphics(*this, 8, ex, ey, ew, eh)) {
                if (elem.label) {
                    elem.label->draw(
                        r,
                        ex + elem.getAttribute(UIElement::MARGIN_LEFT),
                        ey + elem.getAttribute(UIElement::MARGIN_TOP),
                        elem.getColor(i == m_selectedElemIdx),
                        static_cast<uint32_t>(elem.getAttribute(UIElement::FONT_SHADOW_COLOR))
                    );
                }
            }
        }
    }

    if (selIdx >= 0 && selIdx < static_cast<int>(m_elements.size()) &&
        m_elements[selIdx]->getAttribute(UIElement::SELECTION_ARROWS) == UIElement::SELECTION_ARROWS_BIT) {
        const UIElement &elem = *m_elements[selIdx];
        int x = contentX + getElemXAnchor(elem, focusW);
        int y = listTopY + getElemStartY(selIdx) - m_focusStartY;
        r.setClip(x, y, elem.getWidth(), elem.getHeight());
        gGame->drawUIGraphics(*this, 10, x, y, elem.getWidth(), elem.getHeight());
    }
    r.resetClip();
}

void UILayout::loadFromResource(int resId) {
    if (!gGame) return;
    gGame->res.loadBatch(resId);
    const auto *data = gGame->res.getLoadedResData(resId);
    if (!data || data->empty()) return;
    int pos = 0;
    int len = static_cast<int>(data->size());
    elemDefaultAttributes = readAttributesFromStream(data->data(), pos, len, kElemFlagMasks, 9, 15, 22);
    layoutAttributes = readAttributesFromStream(data->data(), pos, len, kLayoutFlagMasks, 6, 20, 26);
}

std::vector<int32_t> UILayout::readAttributesFromStream(
    const uint8_t *data, int &pos, int len,
    const int * /*flagMasks*/, int flagCount,
    int regularAttrEnd, int colorAttrEnd) {
    if (pos + 4 > len) return {};
    uint32_t existingMask = static_cast<uint32_t>(readI32(data, pos));
    pos += 4;
    if (existingMask == 0) return {};

    int clzIndex = flagCount;
    int paramCount = 0;
    while ((existingMask >> (clzIndex - 1)) != 0 && clzIndex < 32) {
        paramCount = clzIndex - flagCount;
        clzIndex++;
    }
    std::vector<int32_t> res(static_cast<size_t>(paramCount + 2), 0);
    res[0] = static_cast<int32_t>(existingMask);
    res[1] = 0;
    uint32_t flagBitsMask = (flagCount >= 32) ? 0xFFFFFFFFu : ((1u << flagCount) - 1u);
    if ((flagBitsMask & existingMask) != 0 && pos + 4 <= len) {
        res[1] = readI32(data, pos);
        pos += 4;
    }
    for (int p = 0; p < paramCount; ++p) {
        if ((existingMask & (1u << (p + flagCount))) != 0 && pos + 2 <= len) {
            res[p + 2] = readI16(data, pos);
            pos += 2;
        }
    }
    int cStart = (regularAttrEnd + 2) - flagCount;
    int cEnd = (colorAttrEnd + 2) - flagCount;
    for (int ci = cStart; ci <= cEnd && ci < static_cast<int>(res.size()); ++ci) {
        int rgb555 = res[ci];
        res[ci] = ((rgb555 & 0x7C00) << 9) | ((rgb555 & 0x3E0) << 6) | ((rgb555 & 31) << 3);
    }
    return res;
}

} // namespace bt
