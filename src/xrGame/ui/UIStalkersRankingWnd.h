#pragma once

// ShoC style PDA stalkers ranking window (stalkers_ranking.xml):
// top 20 stalkers with actor's place on the left, selected stalker on the right

#include "xrUICore/Windows/UIWindow.h"

class CUIScrollView;
class CUICharacterInfo;
class CUIStalkerRankingItem;
class CUIXml;

class CUIStalkersRankingWnd final : public CUIWindow
{
    using inherited = CUIWindow;

    CUIScrollView* m_list{};
    CUICharacterInfo* m_character_info{};

public:
    CUIStalkersRankingWnd() : CUIWindow("CUIStalkersRankingWnd") {}

    bool Init();
    void FillList();

    void Show(bool status) override;

    void SelectStalker(CUIStalkerRankingItem* item);

    pcstr GetDebugType() override { return "CUIStalkersRankingWnd"; }

private:
    CUIStalkerRankingItem* AddItem(CUIXml& xml, pcstr node, u16 id, int place, pcstr name, int rank);
};
