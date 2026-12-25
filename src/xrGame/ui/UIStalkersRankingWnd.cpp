#include "StdAfx.h"
#include "UIStalkersRankingWnd.h"
#include "UICharacterInfo.h"
#include "UIXmlInit.h"
#include "UIHelper.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/Static/UIAnimatedStatic.h"
#include "xrUICore/ScrollView/UIScrollView.h"
#include "xrUICore/Windows/UIFrameWindow.h"
#include "xrUICore/Windows/UIFrameLineWnd.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"
#include "character_community.h"
#include "InventoryOwner.h"
#include "Entity_alive.h"
#include "Actor.h"
#include "Level.h"
#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"

constexpr pcstr STALKERS_RANKING_XML = "stalkers_ranking.xml";
constexpr pcstr STALKERS_RANKING_CHARACTER_XML = "stalkers_ranking_character.xml";
constexpr size_t TOP_STALKERS_COUNT = 20;

class CUIStalkerRankingItem final : public CUIWindow, public CUISelectable
{
    CUIStalkersRankingWnd* m_owner;
    CUIStatic* m_texts[3]{};
    u32 m_name_color{};
    u32 m_highlight_color{};

public:
    u16 m_id;

    CUIStalkerRankingItem(CUIStalkersRankingWnd* owner, CUIXml& xml, pcstr node, u16 id)
        : CUIWindow("CUIStalkerRankingItem"), m_owner(owner), m_id(id)
    {
        CUIXmlInit::InitWindow(xml, node, 0, this);

        string256 path;
        for (int i = 1; i <= 3; ++i)
        {
            xr_sprintf(path, "%s:text_%d", node, i);
            CUIStatic* text = m_texts[i - 1] = UIHelper::CreateStatic(xml, path, this, false);
            if (i == 2)
            {
                m_name_color = text ? text->GetTextColor() : 0;
                m_highlight_color = color_argb(xml.ReadAttribInt(path, 0, "hA", 255),
                    xml.ReadAttribInt(path, 0, "hR", 255), xml.ReadAttribInt(path, 0, "hG", 255),
                    xml.ReadAttribInt(path, 0, "hB", 255));
            }
        }

        xr_sprintf(path, "%s:auto", node);
        if (xml.NavigateToNode(path))
            CUIXmlInit::InitAutoStaticGroup(xml, path, 0, this);
    }

    void SetTexts(pcstr place, pcstr name, pcstr rank)
    {
        pcstr values[] = { place, name, rank };
        for (int i = 0; i < 3; ++i)
        {
            if (m_texts[i] && values[i])
                m_texts[i]->SetTextST(values[i]);
        }
    }

    void SetSelected(bool b) override
    {
        CUISelectable::SetSelected(b);
        if (m_texts[1])
            m_texts[1]->SetTextColor(b ? m_highlight_color : m_name_color);
    }

    bool OnMouseDown(int mouse_btn) override
    {
        if (mouse_btn == MOUSE_1 && m_id != u16(-1))
        {
            m_owner->SelectStalker(this);
            return true;
        }
        return CUIWindow::OnMouseDown(mouse_btn);
    }
};

namespace
{
struct SStalkerRank
{
    u16 id;
    int rank;
    shared_str name;
};

bool IsRankedCommunity(CHARACTER_COMMUNITY_INDEX index)
{
    CHARACTER_COMMUNITY community;
    community.set(index);
    const shared_str& id = community.id();
    return id != "zombied" && id != "monolith" && id != "arena_enemy" && id != "trader";
}

void CollectStalkers(xr_vector<SStalkerRank>& stalkers)
{
    if (!ai().get_alife())
        return;

    for (const auto& [id, object] : ai().alife().objects().objects())
    {
        const bool is_actor = smart_cast<CSE_ALifeCreatureActor*>(object) != nullptr;
        if (!is_actor && !smart_cast<CSE_ALifeHumanStalker*>(object))
            continue;

        auto* trader = smart_cast<CSE_ALifeTraderAbstract*>(object);
        auto* creature = smart_cast<CSE_ALifeCreatureAbstract*>(object);
        if (!trader || !creature)
            continue;

        int rank = trader->m_rank;
        bool alive = creature->g_Alive();
        CHARACTER_COMMUNITY_INDEX community = trader->m_community_index;

        // Server entity of online object may be out of date
        IGameObject* online = Level().Objects.net_Find(id);
        if (const auto* owner = smart_cast<CInventoryOwner*>(online))
        {
            rank = owner->Rank();
            community = owner->Community();
        }
        if (const auto* entity = smart_cast<CEntityAlive*>(online))
            alive = entity->g_Alive();

        if (!alive || (!is_actor && !IsRankedCommunity(community)))
            continue;

        stalkers.push_back({ id, rank, trader->m_character_name.c_str() });
    }

    std::stable_sort(stalkers.begin(), stalkers.end(),
        [](const SStalkerRank& a, const SStalkerRank& b) { return a.rank > b.rank; });
}
} // namespace

bool CUIStalkersRankingWnd::Init()
{
    CUIXml xml;
    if (!xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, STALKERS_RANKING_XML, false))
        return false;

    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);

    CUIFrameWindow* info_frame = UIHelper::CreateFrameWindow(xml, "info_frame_window", this);
    CUIXmlInit::InitAutoStaticGroup(xml, "left_auto", 0, info_frame);
    if (CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "info_frame_line", info_frame, false))
    {
        std::ignore = UIHelper::CreateStatic(xml, "info_frame_line:title", header, false);
        if (xml.NavigateToNode("a_static"))
        {
            auto* anim = xr_new<CUIAnimatedStatic>();
            anim->SetAutoDelete(true);
            header->AttachChild(anim);
            CUIXmlInit::InitAnimatedStatic(xml, "a_static", 0, anim);
        }
    }
    m_list = UIHelper::CreateScrollView(xml, "list", info_frame);

    CUIFrameWindow* chicon_frame = UIHelper::CreateFrameWindow(xml, "chicon_frame_window", this);
    CUIXmlInit::InitAutoStaticGroup(xml, "right_auto", 0, chicon_frame);
    std::ignore = UIHelper::CreateFrameLine(xml, "chicon_frame_line", chicon_frame, false);

    m_character_info = xr_new<CUICharacterInfo>();
    m_character_info->SetAutoDelete(true);
    chicon_frame->AttachChild(m_character_info);
    Fvector2 pos, size;
    pos.x = xml.ReadAttribFlt("character_info", 0, "x");
    pos.y = xml.ReadAttribFlt("character_info", 0, "y");
    size.x = xml.ReadAttribFlt("character_info", 0, "width");
    size.y = xml.ReadAttribFlt("character_info", 0, "height");
    m_character_info->InitCharacterInfo(pos, size, STALKERS_RANKING_CHARACTER_XML);
    m_character_info->ClearInfo();
    return true;
}

void CUIStalkersRankingWnd::Show(bool status)
{
    inherited::Show(status);
    if (status)
        FillList();
}

CUIStalkerRankingItem* CUIStalkersRankingWnd::AddItem(CUIXml& xml, pcstr node, u16 id, int place, pcstr name, int rank)
{
    auto* item = xr_new<CUIStalkerRankingItem>(this, xml, node, id);

    string16 place_str{}, rank_str{};
    if (place > 0)
        xr_sprintf(place_str, "%d.", place);
    if (id != u16(-1))
        xr_sprintf(rank_str, "%d", rank);
    item->SetTexts(place > 0 ? place_str : nullptr, name, id != u16(-1) ? rank_str : nullptr);

    m_list->AddWindow(item, true);
    return item;
}

void CUIStalkersRankingWnd::FillList()
{
    m_list->Clear();
    m_character_info->ClearInfo();

    CUIXml xml;
    xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, STALKERS_RANKING_XML);

    xr_vector<SStalkerRank> stalkers;
    CollectStalkers(stalkers);

    const u16 actor_id = Actor() ? Actor()->ID() : u16(-1);
    CUIStalkerRankingItem* actor_item = nullptr;
    bool actor_in_top = false;

    for (size_t i = 0; i < stalkers.size(); ++i)
    {
        const SStalkerRank& s = stalkers[i];
        const bool is_actor = s.id == actor_id;
        if (i >= TOP_STALKERS_COUNT && (!is_actor || actor_in_top))
            continue;

        if (i >= TOP_STALKERS_COUNT)
            std::ignore = AddItem(xml, "stalkers_list:item_ellipsis", u16(-1), 0, nullptr, 0);

        auto* item = AddItem(xml, is_actor ? "stalkers_list:item_actor" : "stalkers_list:item_human", s.id,
            int(i + 1), s.name.c_str(), s.rank);
        if (is_actor)
        {
            actor_item = item;
            actor_in_top = i < TOP_STALKERS_COUNT;
        }
    }

    if (stalkers.empty())
        std::ignore = AddItem(xml, "stalkers_list:no_items", u16(-1), 0, nullptr, 0);

    if (actor_item)
        SelectStalker(actor_item);
    m_list->ScrollToBegin();
}

void CUIStalkersRankingWnd::SelectStalker(CUIStalkerRankingItem* item)
{
    m_list->SetSelected(item);
    m_character_info->InitCharacter(item->m_id);
}
