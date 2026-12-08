#pragma once
// Nokia Bounce Tales (2008) — Native C++17 port of TextLabel, UIElement, and UILayout
// Includes CJK-aware word wrapping + direct touch hit-testing & drag scrolling for Lumia 1020.

#include "bt_renderer.h"
#include "bt_types.h"

#include <QString>
#include <cstdint>
#include <memory>
#include <vector>

namespace bt {

class UILayout;

struct UiHitRect {
    float x = 0, y = 0, w = 0, h = 0;
    int index = -1;
    int action = -1;
    bool contains(float px, float py) const {
        return w > 0 && h > 0 && px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

class TextLabel {
public:
    static constexpr int kIconGap = 7; // Exact 240 >>> 5 spacing from original Nokia storybook

    QString rawText;
    int textBlockWidth = 0;
    int textBlockHeight = 0;

    TextLabel() = default;
    TextLabel(const QString &text, int maxWidth, int fontId, int flags, int iconImageId);

    void draw(HdRenderer &r, int startX, int startY, uint32_t textColor, uint32_t shadowColor) const;

private:
    bool m_iconBeside = false;
    std::vector<QString> m_lines;
    int m_iconImageId = -1;
    int m_flags = 0;
    int m_fontId = -3;
    int m_shadowType = 1;
    int m_linesBesideIcon = 0;
    int m_maxBesideWidth = 0;
    int m_iconWidth = 0;
    int m_iconHeight = 0;
};

class UIElement {
public:
    static constexpr int FONT_SHADOW_TYPE = 0;
    static constexpr int TEXT_ALIGNMENT = 1;
    static constexpr int ICON_ALIGNMENT = 2;
    static constexpr int FLAG_3 = 3;
    static constexpr int FLAG_4 = 4;
    static constexpr int AUTO_WIDTH = 5;
    static constexpr int ANCHOR_H = 6;
    static constexpr int SELECTION_ARROWS = 7;
    static constexpr int INHERIT_WIDTH = 8;
    static constexpr int FONT = 9;
    static constexpr int FIXED_WIDTH = 10;
    static constexpr int MARGIN_TOP = 11;
    static constexpr int MARGIN_BOTTOM = 12;
    static constexpr int MARGIN_LEFT = 13;
    static constexpr int MARGIN_RIGHT = 14;
    static constexpr int FONT_TEXT_COLOR = 15;
    static constexpr int FONT_SHADOW_COLOR = 16;
    static constexpr int COLOR_17 = 17;
    static constexpr int FONT_TEXT_COLOR_SELECTED = 18;
    static constexpr int FONT_TEXT_COLOR_DISABLED = 19;
    static constexpr int FONT_TEXT_COLOR_SELECTED_DISABLED = 20;
    static constexpr int SELECTION_BACKGROUND_COLOR = 21;
    static constexpr int SELECTION_BORDER_COLOR = 22;

    static constexpr int AUTO_WIDTH_BIT = 256;
    static constexpr int ANCHOR_H_BIT = 512;
    static constexpr int SELECTION_ARROWS_BIT = 2048;
    static constexpr int INHERIT_WIDTH_BIT = 4096;

    UILayout *parentUI = nullptr;
    bool isEnabled = true;
    std::unique_ptr<TextLabel> label;
    int action = -1;

    UIElement() = default;
    UIElement(const QString &str, int iconImageId, UILayout *parent, int act);

    int getAttribute(int aid) const;
    void setAttribute(int aid, int value);
    uint32_t getColor(bool selected) const;
    void setText(const QString &str, int iconImageId);
    bool hasAction() const { return action != -1; }
    int getWidth() const;
    int getHeight() const;

private:
    std::vector<int32_t> m_attributes;
};

class UILayout {
public:
    static constexpr int ELEMENT_ALIGNMENT = 0;
    static constexpr int TITLE_ALIGNMENT = 1;
    static constexpr int SOFTKEY_BAR = 2;
    static constexpr int PACKED_HEIGHT = 3;
    static constexpr int ANCHOR_CENTER = 4;
    static constexpr int SCROLL_WRAPAROUND = 5;
    static constexpr int TITLE_PADDING_TOP = 6;
    static constexpr int TITLE_PADDING_BOTTOM = 7;
    static constexpr int TITLE_PADDING_SIDE = 8;
    static constexpr int OFFSET_LEFT = 9;
    static constexpr int OFFSET_TOP = 10;
    static constexpr int FIXED_WIDTH = 11;
    static constexpr int FIXED_HEIGHT = 12;
    static constexpr int FONT = 13;
    static constexpr int BLOCK_INCREMENT = 14;
    static constexpr int MARGIN_LEFT = 15;
    static constexpr int MARGIN_RIGHT = 16;
    static constexpr int MARGIN_TOP = 17;
    static constexpr int MARGIN_BOTTOM = 18;
    static constexpr int VERTICAL_SPACING = 19;
    static constexpr int CONTENT_PANE_COLOR = 20;
    static constexpr int SOFTKEY_BAR_COLOR = 21;
    static constexpr int BACKGROUND_COLOR = 22;
    static constexpr int BORDER_COLOR = 23;
    static constexpr int FONT_TEXT_COLOR = 24;
    static constexpr int FONT_SHADOW_COLOR = 25;

    static constexpr int SOFTKEY_BAR_BIT = 16;
    static constexpr int PACKED_HEIGHT_BIT = 32;
    static constexpr int ANCHOR_CENTER_BIT = 64;
    static constexpr int SCROLL_WRAPAROUND_BIT = 128;

    static constexpr int SOFTKEY_CENTER = 0;
    static constexpr int SOFTKEY_RIGHT = 1;
    static constexpr int SOFTKEY_LEFT = 2;

    int uiID = 0;
    std::vector<int32_t> elemDefaultAttributes;
    std::vector<int32_t> layoutAttributes;

    // Touch hitboxes populated each draw()
    std::vector<UiHitRect> itemHits;
    UiHitRect scrollUpHit;
    UiHitRect scrollDownHit;
    UiHitRect contentPaneHit;

    static bool attributeExists(int aid, const std::vector<int32_t> &arr);
    static int readAttribute(int aid, const std::vector<int32_t> &arr, int type);
    static void writeAttribute(int aid, int value, std::vector<int32_t> &arr, int type);

    int getAttribute(int aid) const;
    void setElemDefaultAttribute(int aid, int value);
    void setAttribute(int aid, int value);

    void addElement(std::unique_ptr<UIElement> option);
    void clear();
    void resetAttributes();

    int getSelectedOption() const { return m_selectedElemIdx; }
    void setSelectedOption(int elemIdx);
    int getFocusWidth() const;

    void changeSoftkey(int softkey, const QString &text, int type, bool hasText = true);
    void setSoftkey(int softkey, const QString &buttonText, int type, int action, bool z);
    void disableSoftkey(int buttonIdx);
    void setupSoftkeys();

    void setTitle(const QString &str, int bgImage, int flags);
    void updateTitleScroll();

    void handleKeyCode(int keyCode);
    bool handleTouchTap(float lx, float ly);
    void scrollByPixels(int dy);

    void draw(HdRenderer &r);
    void loadFromResource(int resId);

private:
    UIElement *getSelectedElement() const;
    bool isElemInFocus(int elemIdx) const;
    int getElemStartY(int elemIdx) const;
    static int getElemXAnchor(const UIElement &elem, int parentWidth);
    int getLayoutVDim(int i) const;
    int getLayoutHDim() const;
    int getTotalHeight() const;
    int getFocusHeight() const;

    static std::vector<int32_t> readAttributesFromStream(const uint8_t *data, int &pos, int len,
                                                         const int *flagMasks, int flagCount,
                                                         int regularAttrEnd, int colorAttrEnd);

    std::vector<std::unique_ptr<UIElement>> m_elements;
    int m_selectedElemIdx = -1;
    int m_focusStartY = 0;

    std::unique_ptr<TextLabel> m_titleLabel;
    int m_titleImageId = -1;
    int m_titleAnimTimer = 0;
    int m_titleXScroll = 0;
    int m_titleScrollDirection = 1;

    QString m_softkeyTexts[3];
    bool m_softkeyHasText[3] = {false, false, false};
    int m_softkeyActions[3] = {0, 0, 0};
    int m_softkeyTypes[3] = {0, 0, 0};
};

} // namespace bt
