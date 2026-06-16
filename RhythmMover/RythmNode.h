#pragma once

#include "Object.h"
#include "Texture.h"
#include <array>

class INode;
class Texture;

class RythmNode : public Object
{
public:
    RythmNode();
    virtual ~RythmNode();

    virtual void Update() override;
    virtual void Render(HDC _hdc) override;

    bool SetRythmNode(INode* node, int idx);
    void RemoveRythmNode(int index);
    void ResisterPlayer();

    // 슬롯 관련
    Vec2  GetSlotCenter(int idx) const;
    float GetSlotHalfWidth() const;

    bool FindNearestSlot(const Vec2& worldPos,
        int& outIndex,
        Vec2& outCenter) const;

    // ====== 네모(블링크) 설정용 ======
    // 네모 크기를 직접 설정 (가로/세로)
    void SetBlinkRectSize(const Vec2& size);   // 예: { 80.f, 40.f }
    // 네모 투명도 설정 (0.0f = 완전 투명, 1.0f = 완전 불투명)
    void SetBlinkRectAlpha(float alpha01);     // 예: 0.3f

private:
    // 슬롯 노드
    std::array<INode*, 4> m_nodes;

    // 리듬 타이밍
    int   m_curIndex;
    float m_timer;
    float m_oneNodeTimer;
    float m_rythmNodeSlotMaxDistance;

    Texture* m_tex;

    // =================== 네모 효과 관련 멤버 ===================
    std::array<float, 4> m_slotBlinkTimers;   // 각 슬롯 남은 표시 시간
    float                m_slotBlinkDuration; // 한 번 깜빡이는 시간

    Vec2                 m_blinkRectSize;     // 네모 크기 (사용자가 설정)
    BYTE                 m_blinkRectAlpha;    // 0~255 투명도

    // 반투명 네모를 그리는 헬퍼
    void DrawAlphaRect(HDC hdc, const Vec2& center);
};
