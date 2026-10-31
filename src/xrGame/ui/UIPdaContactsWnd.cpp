#include "StdAfx.h"
#include "UIPdaContactsWnd.h"
#include "UICharacterInfo.h"
#include "UIXmlInit.h"
#include "UIHelper.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/Static/UIAnimatedStatic.h"
#include "xrUICore/ScrollView/UIScrollView.h"
#include "xrUICore/Windows/UIFrameWindow.h"
#include "xrUICore/Windows/UIFrameLineWnd.h"
#include "xrServerEntities/character_info.h"
#include "InventoryOwner.h"
#include "PDA.h"
#include "Actor.h"
#include "Level.h"
#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"

constexpr pcstr PDA_CONTACTS_XML = "pda_contacts_new.xml";
constexpr pcstr PDA_CONTACT_CHARACTER_XML = "pda_character.xml";
constexpr float CONTACT_ITEM_HEIGHT = 90.0f;

class CUIPdaContactItem final : public CUIWindow, public CUISelectable
{
    CUIPdaContactsWnd* m_owner;
    CUICharacterInfo* m_info;
    u32 m_name_color{};

public:
    u16 m_id;

    CUIPdaContactItem(CUIPdaContactsWnd* owner, CUIXml& xml, float width, u16 id)
        : CUIWindow("CUIPdaContactItem"), m_owner(owner), m_id(id)
    {
        SetWndSize({ width, CONTACT_ITEM_HEIGHT });

        m_info = xr_new<CUICharacterInfo>();
        m_info->SetAutoDelete(true);
        AttachChild(m_info);
        m_info->InitCharacterInfo({ 0.0f, 0.0f }, GetWndSize(), &xml);
        m_info->InitCharacter(id);
        if (m_info->GetIcon(CUICharacterInfo::eName))
            m_name_color = m_info->UIName().GetTextColor();

        CUIXmlInit::InitAutoStaticGroup(xml, "pda_char_auto_statics", 0, this);
    }

    void SetSelected(bool b) override
    {
        CUISelectable::SetSelected(b);
        if (m_info->GetIcon(CUICharacterInfo::eName))
            m_info->UIName().SetTextColor(b ? color_rgba(255, 255, 255, 255) : m_name_color);
    }

    bool OnMouseDown(int mouse_btn) override
    {
        if (mouse_btn == MOUSE_1)
        {
            m_owner->SelectContact(this);
            return true;
        }
        return CUIWindow::OnMouseDown(mouse_btn);
    }
};

namespace
{
void CreateStatics(CUIXml& xml, pcstr name, CUIWindow* parent)
{
    const auto count = xml.GetNodesNum(xml.GetRoot(), name);
    for (size_t i = 0; i < count; ++i)
        std::ignore = UIHelper::CreateStatic(xml, name, int(i), parent, false);
}
} // namespace

bool CUIPdaContactsWnd::Init()
{
    CUIXml xml;
    if (!xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, PDA_CONTACTS_XML, false))
        return false;
    if (!m_char_xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, PDA_CONTACT_CHARACTER_XML, false))
        return false;

    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);

    CUIFrameWindow* left_frame = UIHelper::CreateFrameWindow(xml, "left_frame_window", this);
    CreateStatics(xml, "left_auto_static", left_frame);
    if (CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "left_frame_line", left_frame, false))
    {
        std::ignore = UIHelper::CreateStatic(xml, "left_frame_line:title", header, false);
        if (xml.NavigateToNode("a_static"))
        {
            auto* anim = xr_new<CUIAnimatedStatic>();
            anim->SetAutoDelete(true);
            header->AttachChild(anim);
            CUIXmlInit::InitAnimatedStatic(xml, "a_static", 0, anim);
        }
    }
    m_list = UIHelper::CreateScrollView(xml, "list", left_frame);

    CUIFrameWindow* right_frame = UIHelper::CreateFrameWindow(xml, "right_frame_window", this);
    CreateStatics(xml, "right_auto_static", right_frame);
    std::ignore = UIHelper::CreateFrameLine(xml, "right_frame_line", right_frame, false);
    m_details = UIHelper::CreateScrollView(xml, "detail_list", right_frame);
    return true;
}

void CUIPdaContactsWnd::GetContacts(xr_vector<u16>& ids) const
{
    ids.clear();
    CPda* pda = Actor() ? Actor()->GetPDA() : nullptr;
    if (!pda)
        return;

    xr_vector<CPda*> pda_list;
    pda->ActivePDAContacts(pda_list);
    for (CPda* contact : pda_list)
    {
        const IGameObject* owner = contact->H_Parent();
        // character info is read from the alife registry
        if (owner && ai().get_alife() &&
            smart_cast<CSE_ALifeTraderAbstract*>(ai().alife().objects().object(owner->ID(), true)))
        {
            ids.push_back(owner->ID());
        }
    }
    std::sort(ids.begin(), ids.end());
}

void CUIPdaContactsWnd::Show(bool status)
{
    inherited::Show(status);
    if (status)
        Reload();
}

void CUIPdaContactsWnd::Update()
{
    inherited::Update();

    if (Device.dwTimeGlobal - m_last_update < 1000)
        return;
    m_last_update = Device.dwTimeGlobal;

    xr_vector<u16> ids;
    GetContacts(ids);
    if (ids != m_contacts)
        Reload();
}

void CUIPdaContactsWnd::Reload()
{
    m_last_update = Device.dwTimeGlobal;
    GetContacts(m_contacts);

    m_list->Clear();
    m_details->Clear();

    CUIPdaContactItem* selected = nullptr;
    for (const u16 id : m_contacts)
    {
        auto* item = xr_new<CUIPdaContactItem>(this, m_char_xml, m_list->GetDesiredChildWidth(), id);
        m_list->AddWindow(item, true);
        if (id == m_selected)
            selected = item;
    }

    if (selected)
        SelectContact(selected);
    else
        m_selected = u16(-1);
}

void CUIPdaContactsWnd::SelectContact(CUIPdaContactItem* item)
{
    m_list->SetSelected(item);
    m_selected = item->m_id;

    m_details->Clear();
    const auto* owner = smart_cast<CInventoryOwner*>(Level().Objects.net_Find(item->m_id));
    if (!owner)
        return;

    const shared_str bio = owner->CharacterInfo().Bio();
    if (bio.empty())
        return;

    CGameFont* font = nullptr;
    u32 color;
    CUIXmlInit::InitFont(m_char_xml, "community_static:text", 0, color, font);

    auto* text = xr_new<CUIStatic>("Biography");
    text->SetWndSize({ m_details->GetDesiredChildWidth(), 10.0f });
    if (font)
        text->SetFont(font);
    text->SetTextColor(color);
    text->SetTextComplexMode(true);
    text->SetTextST(bio.c_str());
    text->AdjustHeightToText();
    m_details->AddWindow(text, true);
}
