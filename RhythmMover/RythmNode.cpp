#include "pch.h"
#include "RythmNode.h"
#include "INode.h"
#include "CameraManager.h"
#include "ResourceManager.h"
#include "Dx12Renderer.h"

#include <array>
#include <iostream>
using std::cout;

// ----------------------------------------------------------
// ������
// ----------------------------------------------------------
RythmNode::RythmNode() :
    m_curIndex(0),
    m_timer(1.f),
    m_oneNodeTimer(0.7f),
    m_rythmNodeSlotMaxDistance(100.f),
    Object()
{
    m_tex = GET_SINGLE(ResourceManager)->GetTexture(L"MainUI");

    // ���� �ʱ�ȭ
    m_nodes.fill(nullptr);

    SetName("RythmNode");

    static Vec2 size = { WINDOW_WIDTH, WINDOW_HEIGHT / 5 };
    static Vec2 pos = { WINDOW_WIDTH / 2.f, WINDOW_HEIGHT - (size.y / 2.f) };
    SetSize(size);
    SetPos(pos);

    // ��� �� �ϴ� �ӽ� ���� (���� �ڵ��� ���ܵ�)
    static float oneSlotX = size.x / 4;
    static float curX = size.x / 8;
    static float y = size.y / 2;

    // ====== �׸� ȿ�� �ʱ�ȭ ======
    m_slotBlinkTimers.fill(0.f);
    m_slotBlinkDuration = 0.3f;               // 0.3�� ���� ���̱�

    m_blinkRectSize = { size.x / 3.7f, size.y * 0.95f };
    m_blinkRectAlpha = static_cast<BYTE>(0.3f * 255.f);
}

// ----------------------------------------------------------
// �Ҹ���
// ----------------------------------------------------------
RythmNode::~RythmNode()
{
    for (auto* item : m_nodes)
    {
        item = nullptr;
    }
}

// ----------------------------------------------------------
// Update
// ----------------------------------------------------------
void RythmNode::Update()
{
    m_timer += fDT;
    if (m_timer >= m_oneNodeTimer)
    {
        // ���� ���� ��� ����
        if (m_nodes[m_curIndex] != nullptr)
        {
            m_nodes[m_curIndex]->Excute();
        }

        cout << "��";
        GET_SINGLE(CameraManager)->StartPulse(38, 0.8f);

        // �� Ÿ�ֿ̹� ���� ���� �׸� �����̱� ����
        m_slotBlinkTimers[m_curIndex] = m_slotBlinkDuration;

        // Ÿ�̸�/�ε��� ����
        m_timer = 0.f;
        m_curIndex++;
        if (m_curIndex > 3)
        {
            m_curIndex = 0;
        }
    }

    // �� ������ ���� ǥ�� �ð� ����
    for (int i = 0; i < (int)m_slotBlinkTimers.size(); ++i)
    {
        if (m_slotBlinkTimers[i] > 0.f)
        {
            m_slotBlinkTimers[i] -= fDT;
            if (m_slotBlinkTimers[i] < 0.f)
                m_slotBlinkTimers[i] = 0.f;
        }
    }

    // ��� ������Ʈ
    for (auto* node : m_nodes)
    {
        if (!node)
            continue;

        node->Update();
    }
}

// ----------------------------------------------------------
// Render
// ----------------------------------------------------------
void RythmNode::Render(HDC _hdc)
{
    Vec2 pos = GetRenderPos();
    Vec2 size = GetRenderSize();

    LONG width = m_tex->GetWidth();
    LONG height = m_tex->GetHeight();

    if (GET_SINGLE(Dx12Renderer)->IsReady())
    {
        RECT dst =
        {
            static_cast<LONG>(pos.x - size.x / 2),
            static_cast<LONG>(pos.y - size.y / 2),
            static_cast<LONG>(pos.x + size.x / 2),
            static_cast<LONG>(pos.y + size.y / 2)
        };
        RECT src = { 0, 0, width, height };
        GET_SINGLE(Dx12Renderer)->DrawTexture(m_tex, dst, 1.f, &src);

        ComponentRender(_hdc);

        for (int i = 0; i < (int)m_nodes.size(); ++i)
        {
            if (!m_nodes[i])
                continue;
            m_nodes[i]->Render(_hdc);
        }

        for (int i = 0; i < (int)m_slotBlinkTimers.size(); ++i)
        {
            if (m_slotBlinkTimers[i] <= 0.f)
                continue;

            Vec2 center = GetSlotCenter(i);
            DrawAlphaRect(_hdc, center);
        }
        return;
    }

    // ���� �� ���
    ::TransparentBlt(_hdc
        , (int)(pos.x - size.x / 2)
        , (int)(pos.y - size.y / 2)
        , (int)size.x
        , (int)size.y
        , m_tex->GetTextureDC()
        , 0, 0, width, height,
        RGB(255, 0, 255));

    ComponentRender(_hdc);

    // ���Կ� �پ� �ִ� ��� ������
    for (int i = 0; i < (int)m_nodes.size(); ++i)
    {
        if (!m_nodes[i])
            continue;
        m_nodes[i]->Render(_hdc);
    }

    // ====== �� ������ �׸�(������) ������ ======
    for (int i = 0; i < (int)m_slotBlinkTimers.size(); ++i)
    {
        if (m_slotBlinkTimers[i] <= 0.f)
            continue;

        Vec2 center = GetSlotCenter(i);
        DrawAlphaRect(_hdc, center);
    }
}

// ----------------------------------------------------------
// ���Կ� INode ����
// ----------------------------------------------------------
bool RythmNode::SetRythmNode(INode* node, int idx)
{
    if (idx < 0 || idx >= (int)m_nodes.size())
        return false;

    if (!node)
    {
        cout << "[SetRythmNode]�� �Ű������� node�� nullptr�Դϴ�\n";
        return false;
    }
    if (m_nodes[idx])
    {
        cout << "�̹� ��尡 �� �ֽ��ϴ�.\n";
        return false;
    }

    m_nodes[idx] = node;
    node->Init();
    return true;
}

// ----------------------------------------------------------
// ���Կ��� ��� ����
// ----------------------------------------------------------
void RythmNode::RemoveRythmNode(int index)
{
    if (index < 0 || index >= (int)m_nodes.size())
        return;

    m_nodes[index] = nullptr;
    m_slotBlinkTimers[index] = 0.f; // Ȥ�� �����ִ� ȿ���� ����
}

// ----------------------------------------------------------
// �÷��̾� ��� (�ʿ� �� ����)
// ----------------------------------------------------------
void RythmNode::ResisterPlayer()
{
    for (int i = 0; i < 4; ++i)
    {
        if (!m_nodes[i])
            continue;
        // TODO: �÷��̾� ���� ������ ������ ���⼭ ó��
    }
}

// =================== ���� ���� ���� ========================

// ���� idx �� �߾� ��ġ
Vec2 RythmNode::GetSlotCenter(int idx) const
{
    Vec2 pos = GetPos();
    Vec2 size = GetSize();

    float slotCount = (float)m_nodes.size();
    float slotW = size.x / slotCount;
    float left = pos.x - size.x * 0.5f;

    Vec2 center;
    center.x = left + slotW * (idx + 0.5f);
    center.y = pos.y;
    return center;
}

// ���� ���� (���� ���� �������� ���)
float RythmNode::GetSlotHalfWidth() const
{
    Vec2 size = GetSize();
    float slotW = size.x / (float)m_nodes.size();
    return slotW * 0.5f;
}

// worldPos ��ó�� �ִ� ���� ����� ���� ã��
bool RythmNode::FindNearestSlot(const Vec2& worldPos,
    int& outIndex,
    Vec2& outCenter) const
{
    outIndex = -1;

    float maxDistSq = m_rythmNodeSlotMaxDistance * m_rythmNodeSlotMaxDistance;
    float bestDistSq = maxDistSq;

    for (int i = 0; i < (int)m_nodes.size(); ++i)
    {
        Vec2 c = GetSlotCenter(i);
        float dx = worldPos.x - c.x;
        float dy = worldPos.y - c.y;
        float distSq = dx * dx + dy * dy;

        if (distSq <= bestDistSq)
        {
            bestDistSq = distSq;
            outIndex = i;
            outCenter = c;
        }
    }

    return (outIndex != -1);
}

// =================== �׸�(������) ���� ========================

// �׸� ũ�� ����
void RythmNode::SetBlinkRectSize(const Vec2& size)
{
    m_blinkRectSize = size;
}

// ������ ���� (0~1)
void RythmNode::SetBlinkRectAlpha(float alpha01)
{
    if (alpha01 < 0.f) alpha01 = 0.f;
    if (alpha01 > 1.f) alpha01 = 1.f;
    m_blinkRectAlpha = static_cast<BYTE>(alpha01 * 255.f);
}

// ������ �׸� �׸��� ����
void RythmNode::DrawAlphaRect(HDC hdc, const Vec2& center)
{
    int w = (int)m_blinkRectSize.x;
    int h = (int)m_blinkRectSize.y;
    if (w <= 0 || h <= 0)
        return;

    if (GET_SINGLE(Dx12Renderer)->IsReady())
    {
        RECT dst =
        {
            static_cast<LONG>(center.x - w * 0.5f),
            static_cast<LONG>(center.y - h * 0.5f),
            static_cast<LONG>(center.x + w * 0.5f),
            static_cast<LONG>(center.y + h * 0.5f)
        };
        GET_SINGLE(Dx12Renderer)->DrawSolidRect(dst, RGB(255, 255, 255), m_blinkRectAlpha / 255.f);
        return;
    }

    // 1. �޸� DC + ��Ʈ�� �غ�
    HDC memDC = CreateCompatibleDC(hdc);
    if (!memDC)
        return;

    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    if (!bmp)
    {
        DeleteDC(memDC);
        return;
    }

    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, bmp);

    // 2. �� �׸� �׸��� (���� ������ �̹���)
    HBRUSH brush = CreateSolidBrush(RGB(255, 255, 255));
    HPEN   pen = CreatePen(PS_SOLID, 0, RGB(255, 255, 255));
    HBRUSH oldBrush = (HBRUSH)SelectObject(memDC, brush);
    HPEN   oldPen = (HPEN)SelectObject(memDC, pen);

    Rectangle(memDC, 0, 0, w, h);

    // GDI ����
    SelectObject(memDC, oldBrush);
    SelectObject(memDC, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);

    // 3. AlphaBlend�� �������ϰ� ���̱�
    BLENDFUNCTION bf = {};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = m_blinkRectAlpha; // 0~255 (������)
    bf.AlphaFormat = 0;                // �ҽ� ���Ĵ� ����, ��� ���ĸ� ���

    int x = (int)(center.x - w * 0.5f);
    int y = (int)(center.y - h * 0.5f);

    AlphaBlend(hdc,
        x, y, w, h,
        memDC,
        0, 0, w, h,
        bf);

    // 4. ����
    SelectObject(memDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
}

