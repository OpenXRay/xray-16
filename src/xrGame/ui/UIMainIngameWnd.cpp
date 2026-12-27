#include "StdAfx.h"

#include "UIMainIngameWnd.h"

#include "UIMessagesWindow.h"
#include "UIZoneMap.h"
#include "Actor.h"
#include "ActorCondition.h"
#include "EntityCondition.h"
#include "CustomOutfit.h"
#include "ActorHelmet.h"
#include "PDA.h"
#include "xrServerEntities/character_info.h"
#include "Inventory.h"
#include "UIGameSP.h"
#include "WeaponMagazined.h"
#include "Missile.h"
#include "Grenade.h"
#include "xrServerEntities/xrServer_Objects_ALife.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "game_cl_base.h"
#include "Level.h"
#include "seniority_hierarchy_holder.h"
#include "date_time.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"
#include "xrEngine/LightAnimLibrary.h"
#include "UIInventoryUtilities.h"
#include "UIHelper.h"
#include "UIMotionIcon.h"
#include "xrEngine/xr_level_controller.h"
#include "UIXmlInit.h"
#include "UIPdaMsgListItem.h"
#include "UIPdaWnd.h"
#include "alife_registry_wrappers.h"
#ifdef DEBUG
#include "attachable_item.h"
#include "xrEngine/xr_input.h"
#endif
#include "xrUICore/ScrollView/UIScrollView.h"
#include "map_hint.h"
#include "game_news.h"
#include "static_cast_checked.hpp"
#include "game_cl_capture_the_artefact.h"
#include "UIHudStatesWnd.h"
#include "UIActorMenu.h"
#include "xrUICore/ProgressBar/UIProgressShape.h" // for g_MissileForceShape
#include "UIArtefactPanel.h"

#include "Include/xrRender/Kinematics.h"

using namespace InventoryUtilities;

// BOOL		g_old_style_ui_hud			= FALSE;

static constexpr pcstr MAININGAME_XML = "maingame.xml";

CUIMainIngameWnd::CUIMainIngameWnd()
    : CUIWindow(CUIMainIngameWnd::GetDebugType()), UIZoneMap(xr_new<CUIZoneMap>()) {}

extern CUIProgressShape* g_MissileForceShape;

CUIMainIngameWnd::~CUIMainIngameWnd()
{
    DestroyFlashingIcons();
    xr_delete(UIZoneMap);
    HUD_SOUND_ITEM::DestroySound(m_contactSnd);
    xr_delete(g_MissileForceShape);
    xr_delete(UIWeaponJammedIcon);
    xr_delete(UIInvincibleIcon);
    xr_delete(UIArtefactIcon);
    xr_delete(UIArtefactPanel);
}

void CUIMainIngameWnd::Init()
{
    ZoneScoped;

    CUIXml uiXml;
    uiXml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, MAININGAME_XML);

    if (!CUIXmlInit::InitWindow(uiXml, "main", 0, this, false))
        SetWndSize({ UI_BASE_WIDTH, UI_BASE_HEIGHT });

    Enable(false);

    //	AttachChild					(&UIStaticHealth);	xml_init.InitStatic			(uiXml, "static_health", 0,
    //&UIStaticHealth);
    //	AttachChild					(&UIStaticArmor);	xml_init.InitStatic			(uiXml, "static_armor", 0,
    //&UIStaticArmor);
    //	AttachChild					(&UIWeaponBack);
    //	xml_init.InitStatic			(uiXml, "static_weapon", 0, &UIWeaponBack);

    /*	UIWeaponBack.AttachChild	(&UIWeaponSignAmmo);
	xml_init.InitStatic			(uiXml, "static_ammo", 0, &UIWeaponSignAmmo);
	UIWeaponSignAmmo.SetEllipsis	(CUIStatic::eepEnd, 2);

	UIWeaponBack.AttachChild	(&UIWeaponIcon);
	xml_init.InitStatic			(uiXml, "static_wpn_icon", 0, &UIWeaponIcon);
	UIWeaponIcon.SetShader		(GetEquipmentIconsShader());
	UIWeaponIcon_rect			= UIWeaponIcon.GetWndRect();
*/ //---------------------------------------------------------
    UIPickUpItemIcon = UIHelper::CreateStatic(uiXml, "pick_up_item", this);
    UIPickUpItemIcon->SetShader(GetEquipmentIconsShader());

    m_iPickUpItemIconWidth = UIPickUpItemIcon->GetWidth();
    m_iPickUpItemIconHeight = UIPickUpItemIcon->GetHeight();
    m_iPickUpItemIconX = UIPickUpItemIcon->GetWndRect().left;
    m_iPickUpItemIconY = UIPickUpItemIcon->GetWndRect().top;
    //---------------------------------------------------------

    // Подсказки, которые возникают при наведении прицела на объект
    UIStaticQuickHelp = UIHelper::CreateStatic(uiXml, "quick_info", this);

    uiXml.SetLocalRoot(uiXml.GetRoot());

    m_UIIcons = UIHelper::CreateScrollView(uiXml, "icons_scroll_view", this);

    m_ind_bleeding = UIHelper::CreateStatic(uiXml, "indicator_bleeding", this, false);
    m_ind_radiation = UIHelper::CreateStatic(uiXml, "indicator_radiation", this, false);
    m_ind_starvation = UIHelper::CreateStatic(uiXml, "indicator_starvation", this, false);
    m_ind_weapon_broken = UIHelper::CreateStatic(uiXml, "indicator_weapon_broken", this, false);
    m_ind_helmet_broken = UIHelper::CreateStatic(uiXml, "indicator_helmet_broken", this, false);
    m_ind_outfit_broken = UIHelper::CreateStatic(uiXml, "indicator_outfit_broken", this, false);
    m_ind_overweight = UIHelper::CreateStatic(uiXml, "indicator_overweight", this, false);

    if ((m_ind_boost_psy = UIHelper::CreateStatic(uiXml, "indicator_booster_psy", this, false)))
        m_ind_boost_psy->Show(false);

    if ((m_ind_boost_radia = UIHelper::CreateStatic(uiXml, "indicator_booster_radia", this, false)))
        m_ind_boost_radia->Show(false);

    if ((m_ind_boost_chem = UIHelper::CreateStatic(uiXml, "indicator_booster_chem", this, false)))
        m_ind_boost_chem->Show(false);

    if ((m_ind_boost_wound = UIHelper::CreateStatic(uiXml, "indicator_booster_wound", this, false)))
        m_ind_boost_wound->Show(false);

    if ((m_ind_boost_weight = UIHelper::CreateStatic(uiXml, "indicator_booster_weight", this, false)))
        m_ind_boost_weight->Show(false);

    if ((m_ind_boost_health = UIHelper::CreateStatic(uiXml, "indicator_booster_health", this, false)))
        m_ind_boost_health->Show(false);

    if ((m_ind_boost_power = UIHelper::CreateStatic(uiXml, "indicator_booster_power", this, false)))
        m_ind_boost_power->Show(false);

    if ((m_ind_boost_rad = UIHelper::CreateStatic(uiXml, "indicator_booster_rad", this, false)))
        m_ind_boost_rad->Show(false);

    // Загружаем иконки
    /*	if ( IsGameTypeSingle() )
        {
            xml_init.InitStatic		(uiXml, "starvation_static", 0, &UIStarvationIcon);
            UIStarvationIcon.Show	(false);

    //		xml_init.InitStatic		(uiXml, "psy_health_static", 0, &UIPsyHealthIcon);
    //		UIPsyHealthIcon.Show	(false);
        }
    */
    UIWeaponJammedIcon = UIHelper::CreateStatic(uiXml, "weapon_jammed_static", NULL);
    UIWeaponJammedIcon->Show(false);

    //	xml_init.InitStatic			(uiXml, "radiation_static", 0, &UIRadiaitionIcon);
    //	UIRadiaitionIcon.Show		(false);

    //	xml_init.InitStatic			(uiXml, "wound_static", 0, &UIWoundIcon);
    //	UIWoundIcon.Show			(false);

    UIInvincibleIcon = UIHelper::CreateStatic(uiXml, "invincible_static", NULL);
    UIInvincibleIcon->Show(false);

    if ((GameID() == eGameIDArtefactHunt) || (GameID() == eGameIDCaptureTheArtefact))
    {
        UIArtefactIcon = UIHelper::CreateStatic(uiXml, "artefact_static", NULL);
        UIArtefactIcon->Show(false);
    }

    const static shared_str warningStrings[7] = {"jammed", "radiation", "wounds", "starvation", "fatigue",
        "invincible", "artefact"};

    // Загружаем пороговые значения для индикаторов
    EWarningIcons j = ewiWeaponJammed;
    while (j < ewiInvincible)
    {
        // Читаем данные порогов для каждого индикатора
        shared_str cfgRecord =
            pSettings->r_string("main_ingame_indicators_thresholds", warningStrings[static_cast<int>(j) - 1].c_str());
        u32 count = _GetItemCount(cfgRecord.c_str());

        char singleThreshold[8];
        float f = 0;
        for (u32 k = 0; k < count; ++k)
        {
            _GetItem(cfgRecord.c_str(), k, singleThreshold);
            sscanf(singleThreshold, "%f", &f);

            m_Thresholds[j].push_back(f);
        }

        j = static_cast<EWarningIcons>(j + 1);
    }

    // Flashing icons initialize
    uiXml.SetLocalRoot(uiXml.NavigateToNode("flashing_icons"));
    InitFlashingIcons(&uiXml);

    uiXml.SetLocalRoot(uiXml.GetRoot());

    UIMotionIcon = xr_new<CUIMotionIcon>();
    UIMotionIcon->SetAutoDelete(true);
    const bool attachedToMinimap = UIMotionIcon->Init();

    //индикаторы
    UIZoneMap->Init(attachedToMinimap, uiXml);

    if (attachedToMinimap)
    {
        UIZoneMap->MapFrame().AttachChild(UIMotionIcon);
        UIMotionIcon->AttachToMinimap(UIZoneMap->MapFrame().GetWndRect());
    }
    else
    {
        AttachChild(UIMotionIcon);
    }

    if (IsGameTypeSingle() && uiXml.NavigateToNode("artefact_panel", 0))
    {
        UIArtefactPanel = xr_new<CUIArtefactPanel>();
        UIArtefactPanel->InitFromXML(uiXml, "artefact_panel", 0);
        this->AttachChild(UIArtefactPanel);
    }

    m_ui_hud_states = xr_new<CUIHudStatesWnd>();
    m_ui_hud_states->SetAutoDelete(true);
    AttachChild(m_ui_hud_states);
    m_ui_hud_states->InitFromXml(uiXml, "hud_states");

    int i = 0;
    while (true)
    {
        string32 path;
        xr_sprintf(path, "quick_slot%d", i);

        CUIStatic* slot = UIHelper::CreateStatic(uiXml, path, this, false);
        if (!slot)
            break;

        xr_strcat(path, ":counter");
        UIHelper::CreateStatic(uiXml, path, slot);

        m_quick_slots_icons.push_back(slot);

        xr_sprintf(path, "quick_slot%d_text", i);
        m_quick_slots_texts.emplace_back(UIHelper::CreateStatic(uiXml, path, this));

        i++;
    }

    HUD_SOUND_ITEM::LoadSound("maingame_ui", "snd_new_contact", m_contactSnd, SOUND_TYPE_IDLE);
}

void CUIMainIngameWnd::Draw()
{
    ZoneScoped;

    UIZoneMap->visible = true;
    UIZoneMap->Render();

    CActor* actor = smart_cast<CActor*>(Level().CurrentViewEntity());
    if (!actor || !actor->g_Alive())
        return;

    CUIWindow::Draw();

    RenderQuickInfos(actor);
}

void CUIMainIngameWnd::SetMPChatLog(CUIWindow* pChat, CUIWindow* pLog)
{
    m_pMPChatWnd = pChat;
    m_pMPLogWnd = pLog;
}

void CUIMainIngameWnd::Update()
{
    ZoneScoped;

    CUIWindow::Update();

    if (m_pMPChatWnd)
        m_pMPChatWnd->Update();

    if (m_pMPLogWnd)
        m_pMPLogWnd->Update();

    const auto actor = smart_cast<CActor*>(Level().CurrentViewEntity());

    UIZoneMap->Update(actor);
    UpdateMotionIcon(actor);

    if (!actor)
        return;

    //	UIHealthBar.SetProgressPos	(actor->GetfHealth()*100.0f);

    UpdatePickUpItem();

    if (Device.dwFrame % 10)
        return;

    game_PlayerState* lookat_player = Game().local_player;
    if (Level().IsDemoPlayStarted())
    {
        lookat_player = Game().lookat_player();
    }
    bool b_God = (GodMode() || (!lookat_player)) ? true : lookat_player->testFlag(GAME_PLAYER_FLAG_INVINCIBLE);
    if (b_God)
    {
        SetWarningIconColor(ewiInvincible, 0xffffffff);
    }
    else
    {
        SetWarningIconColor(ewiInvincible, 0x00ffffff);
    }

    UpdateMainIndicators(actor);
    if (IsGameTypeSingle())
        return;

    // ewiArtefact
    if (GameID() == eGameIDArtefactHunt)
    {
        bool b_Artefact = !!(actor->inventory().ItemFromSlot(ARTEFACT_SLOT));
        if (b_Artefact)
        {
            SetWarningIconColor(ewiArtefact, 0xffffff00);
        }
        else
        {
            SetWarningIconColor(ewiArtefact, 0x00ffffff);
        }
    }
    else if (GameID() == eGameIDCaptureTheArtefact)
    {
        // this is a bad style... It left for backward compatibility
        // need to move this logic into UIGameCTA class
        // bool b_Artefact = (NULL != m_pActor->inventory().ItemFromSlot(ARTEFACT_SLOT));
        game_cl_CaptureTheArtefact* cta_game = static_cast_checked<game_cl_CaptureTheArtefact*>(&Game());
        R_ASSERT(cta_game);
        R_ASSERT(lookat_player);

        if ((actor->ID() == cta_game->GetGreenArtefactOwnerID()) ||
            (actor->ID() == cta_game->GetBlueArtefactOwnerID()))
        {
            SetWarningIconColor(ewiArtefact, 0xffff0000);
        }
        else if (actor->inventory().ItemFromSlot(ARTEFACT_SLOT)) // own artefact
        {
            SetWarningIconColor(ewiArtefact, 0xff00ff00);
        }
        else
        {
            SetWarningIconColor(ewiArtefact, 0x00ffffff);
        }
    }
} // update

void SetActorVisibility(u16 who_id, float value)
{
    if (!IsGameTypeSingle())
        return;

    if (auto mainingame = CurrentGameUI()->UIMainIngameWnd)
        mainingame->SetActorVisibility(who_id, value);
}

void CUIMainIngameWnd::SetActorVisibility(const ALife::_OBJECT_ID who_id, float value)
{
    const auto it = std::find(m_npc_visibility.begin(), m_npc_visibility.end(), who_id);

    if (it == m_npc_visibility.end() && !fis_zero(value))
    {
        m_npc_visibility.push_back({ who_id, value });
    }
    else if (fis_zero(value))
    {
        if (it != m_npc_visibility.end())
            m_npc_visibility.erase(it);
    }
    else
    {
        it->value = value;
    }

    m_npc_visibility_changed = true;
}

void CUIMainIngameWnd::RenderQuickInfos(const CActor* actor) const
{
    if (!actor)
        return;

    static CGameObject* pObject = nullptr;
    LPCSTR actor_action = actor->GetDefaultActionForObject();
    UIStaticQuickHelp->Show(nullptr != actor_action);

    if (nullptr != actor_action)
    {
        if (xr_stricmp(actor_action, UIStaticQuickHelp->GetText()))
            UIStaticQuickHelp->SetTextST(actor_action);
    }

    if (pObject != actor->ObjectWeLookingAt())
    {
        UIStaticQuickHelp->SetTextST(actor_action ? actor_action : " ");
        UIStaticQuickHelp->ResetColorAnimation();
        pObject = actor->ObjectWeLookingAt();
    }
}

void CUIMainIngameWnd::ReceiveNews(const GAME_NEWS_DATA* news)
{
    VERIFY(news->texture_name.size());

    CurrentGameUI()->m_pMessagesWnd->AddIconedPdaMessage(news);
    CurrentGameUI()->UpdatePda();
}

void CUIMainIngameWnd::SetWarningIconColorUI(CUIStatic* s, const u32 cl)
{
    int bOn = (cl >> 24);
    bool bIsShown = s->IsShown();

    if (bOn)
    {
        s->SetTextureColor(cl);
    }

    if (bOn && !bIsShown)
    {
        m_UIIcons->AddWindow(s, false);
        s->Show(true);
    }

    if (!bOn && bIsShown)
    {
        m_UIIcons->RemoveWindow(s);
        s->Show(false);
    }
}

void CUIMainIngameWnd::SetWarningIconColor(EWarningIcons icon, const u32 cl)
{
    bool bMagicFlag = true;

    // Задаем цвет требуемой иконки
    switch (icon)
    {
    case ewiAll:
        bMagicFlag = false;
        [[fallthrough]];

    case ewiWeaponJammed:
        SetWarningIconColorUI(UIWeaponJammedIcon, cl);
        if (bMagicFlag)
            break;
        [[fallthrough]];

    /*	case ewiRadiation:
            SetWarningIconColorUI	(&UIRadiaitionIcon, cl);
            if (bMagicFlag) break;
        case ewiWound:
            SetWarningIconColorUI	(&UIWoundIcon, cl);
            if (bMagicFlag) break;

        case ewiStarvation:
            SetWarningIconColorUI	(&UIStarvationIcon, cl);
            if (bMagicFlag) break;
        case ewiPsyHealth:
            SetWarningIconColorUI	(&UIPsyHealthIcon, cl);
            if (bMagicFlag) break;
    */
    case ewiInvincible:
        SetWarningIconColorUI(UIInvincibleIcon, cl);
        if (bMagicFlag)
            break;
        break;
    case ewiArtefact: SetWarningIconColorUI(UIArtefactIcon, cl); break;

    default: R_ASSERT(!"Unknown warning icon type");
    }
}

void CUIMainIngameWnd::TurnOffWarningIcon(EWarningIcons icon) { SetWarningIconColor(icon, 0x00ffffff); }
void CUIMainIngameWnd::SetFlashIconState_(EFlashingIcons type, bool enable)
{
    // Включаем анимацию требуемой иконки
    auto  icon = m_FlashingIcons.find(type);
    R_ASSERT2(icon != m_FlashingIcons.end(), "Flashing icon with this type not existed");
    icon->second->Show(enable);
}

void CUIMainIngameWnd::InitFlashingIcons(CUIXml* node)
{
    ZoneScoped;

    const char* const flashingIconNodeName = "flashing_icon";
    int staticsCount = node->GetNodesNum("", 0, flashingIconNodeName);

    CUIStatic* pIcon = NULL;
    // Пробегаемся по всем нодам и инициализируем из них статики
    for (int i = 0; i < staticsCount; ++i)
    {
        pIcon = xr_new<CUIStatic>(flashingIconNodeName);
        CUIXmlInit::InitStatic(*node, flashingIconNodeName, i, pIcon);
        shared_str iconType = node->ReadAttrib(flashingIconNodeName, i, "type", "none");

        // Теперь запоминаем иконку и ее тип
        EFlashingIcons type = efiPdaTask;

        if (iconType == "pda")
            type = efiPdaTask;
        else if (iconType == "mail")
            type = efiMail;
        else
            R_ASSERT(!"Unknown type of mainingame flashing icon");

        R_ASSERT2(m_FlashingIcons.find(type) == m_FlashingIcons.end(), "Flashing icon with this type already exists");

        CUIStatic*& val = m_FlashingIcons[type];
        val = pIcon;

        AttachChild(pIcon);
        pIcon->Show(false);
    }
}

void CUIMainIngameWnd::DestroyFlashingIcons()
{
    for (auto  it = m_FlashingIcons.begin(); it != m_FlashingIcons.end(); ++it)
    {
        DetachChild(it->second);
        xr_delete(it->second);
    }

    m_FlashingIcons.clear();
}

void CUIMainIngameWnd::UpdateFlashingIcons()
{
    for (auto  it = m_FlashingIcons.begin(); it != m_FlashingIcons.end(); ++it)
        it->second->Update();
}

void CUIMainIngameWnd::AnimateContacts(bool b_snd)
{
    UIZoneMap->Counter_ResetClrAnimation();

    if (b_snd)
        HUD_SOUND_ITEM::PlaySound(m_contactSnd, Fvector().set(0, 0, 0), 0, true);
}

void CUIMainIngameWnd::SetPickUpItem(CInventoryItem* PickUpItem) { m_pPickUpItem = PickUpItem; };
void CUIMainIngameWnd::UpdatePickUpItem()
{
    if (!m_pPickUpItem || !Level().CurrentViewEntity() || !smart_cast<CActor*>(Level().CurrentViewEntity()))
    {
        UIPickUpItemIcon->Show(false);
        return;
    };

    shared_str sect_name = m_pPickUpItem->object().cNameSect();

    // properties used by inventory menu
    int m_iGridWidth = pSettings->r_u32(sect_name, "inv_grid_width");
    int m_iGridHeight = pSettings->r_u32(sect_name, "inv_grid_height");

    int m_iXPos = pSettings->r_u32(sect_name, "inv_grid_x");
    int m_iYPos = pSettings->r_u32(sect_name, "inv_grid_y");

    float scale_x = m_iPickUpItemIconWidth / float(m_iGridWidth * INV_GRID_WIDTH);

    float scale_y = m_iPickUpItemIconHeight / float(m_iGridHeight * INV_GRID_HEIGHT);

    scale_x = (scale_x > 1) ? 1.0f : scale_x;
    scale_y = (scale_y > 1) ? 1.0f : scale_y;

    float scale = scale_x < scale_y ? scale_x : scale_y;

    Frect texture_rect;
    texture_rect.lt.set(m_iXPos * INV_GRID_WIDTH, m_iYPos * INV_GRID_HEIGHT);
    texture_rect.rb.set(m_iGridWidth * INV_GRID_WIDTH, m_iGridHeight * INV_GRID_HEIGHT);
    texture_rect.rb.add(texture_rect.lt);
    UIPickUpItemIcon->GetStaticItem()->SetTextureRect(texture_rect);
    UIPickUpItemIcon->SetStretchTexture(true);

    UIPickUpItemIcon->SetWidth(m_iGridWidth * INV_GRID_WIDTH * scale * UI().get_current_kx());
    UIPickUpItemIcon->SetHeight(m_iGridHeight * INV_GRID_HEIGHT * scale);

    UIPickUpItemIcon->SetWndPos(
        Fvector2().set(m_iPickUpItemIconX + (m_iPickUpItemIconWidth - UIPickUpItemIcon->GetWidth()) / 2.0f,
            m_iPickUpItemIconY + (m_iPickUpItemIconHeight - UIPickUpItemIcon->GetHeight()) / 2.0f));

    UIPickUpItemIcon->SetTextureColor(color_rgba(255, 255, 255, 192));
    UIPickUpItemIcon->Show(true);
};

void CUIMainIngameWnd::OnConnected()
{
    ZoneScoped;
    UIZoneMap->SetupCurrentMap();
    if (m_ui_hud_states)
    {
        m_ui_hud_states->on_connected();
    }
}

void CUIMainIngameWnd::OnSectorChanged(IRender_Sector::sector_id_t sector) { UIZoneMap->OnSectorChanged(sector); }
void CUIMainIngameWnd::reset_ui()
{
    ZoneScoped;
    m_pPickUpItem = NULL;
    m_npc_visibility.clear();
    m_npc_visibility_changed = true;
    if (m_ui_hud_states)
    {
        m_ui_hud_states->reset_ui();
    }
}

bool CUIMainIngameWnd::IsZoneMapShown() const
{
    return UIZoneMap->visible;
}

void CUIMainIngameWnd::ShowZoneMap(bool status)
{
    UIZoneMap->visible = status;
}

void CUIMainIngameWnd::DrawZoneMap() const
{
    UIZoneMap->Render();
}

void CUIMainIngameWnd::UpdateZoneMap(const CActor* actor)
{
    UIZoneMap->Update(actor);
    UpdateMotionIcon(actor);
}

void CUIMainIngameWnd::UpdateMotionIcon(const CActor* actor)
{
    if (actor)
    {
        UIMotionIcon->SetPower(actor->conditions().GetPower() * 100.0f);
        UIMotionIcon->SetNoise((s16)(0xffff & iFloor(actor->m_snd_noise * 100.0f)));
    }
    if (IsGameTypeSingle())
    {
        if (m_npc_visibility_changed)
        {
            m_npc_visibility_changed = false;
            if (!m_npc_visibility.empty())
            {
                std::sort(m_npc_visibility.begin(), m_npc_visibility.end());
                UIMotionIcon->SetLuminosity(m_npc_visibility.back().value, false);
            }
            else
                UIMotionIcon->SetLuminosity(0.f);
        }
    }
    else
    {
        float luminocity = smart_cast<CGameObject*>(Level().CurrentEntity())->ROS()->get_luminocity();
        float power = log(luminocity > .001f ? luminocity : .001f) * (1.f /*luminocity_factor*/);
        luminocity = exp(power);

        static float cur_lum = luminocity;
        cur_lum = luminocity * 0.01f + cur_lum * 0.99f;
        UIMotionIcon->SetLuminosity((s16)iFloor(cur_lum * 100.0f));
    }
}

void CUIMainIngameWnd::UpdateMainIndicators(const CActor* actor)
{
    if (!actor)
        return;

    UpdateQuickSlots(actor);
    if (IsGameTypeSingle())
        CurrentGameUI()->GetPdaMenu().UpdateRankingWnd();

    u8 flags = 0;
    flags |= LA_CYCLIC;
    flags |= LA_ONLYALPHA;
    flags |= LA_TEXTURECOLOR;
    // Bleeding icon
    if (m_ind_bleeding)
    {
        const float bleeding = actor->conditions().BleedingSpeed();
        if (fis_zero(bleeding, EPS))
        {
            m_ind_bleeding->Show(false);
            m_ind_bleeding->ResetColorAnimation();
        }
        else
        {
            m_ind_bleeding->Show(true);
            if (bleeding < 0.35f)
            {
                m_ind_bleeding->InitTexture("ui_inGame2_circle_bloodloose_green");
                m_ind_bleeding->SetColorAnimation("ui_slow_blinking_alpha", flags);
            }
            else if (bleeding < 0.7f)
            {
                m_ind_bleeding->InitTexture("ui_inGame2_circle_bloodloose_yellow");
                m_ind_bleeding->SetColorAnimation("ui_medium_blinking_alpha", flags);
            }
            else
            {
                m_ind_bleeding->InitTexture("ui_inGame2_circle_bloodloose_red");
                m_ind_bleeding->SetColorAnimation("ui_fast_blinking_alpha", flags);
            }
        }
    }

    // Radiation icon
    if (m_ind_radiation)
    {
        const float radiation = actor->conditions().GetRadiation();
        if (fis_zero(radiation, EPS))
        {
            m_ind_radiation->Show(false);
            m_ind_radiation->ResetColorAnimation();
        }
        else
        {
            m_ind_radiation->Show(true);
            if (radiation < 0.35f)
            {
                m_ind_radiation->InitTexture("ui_inGame2_circle_radiation_green");
                m_ind_radiation->SetColorAnimation("ui_slow_blinking_alpha", flags);
            }
            else if (radiation < 0.7f)
            {
                m_ind_radiation->InitTexture("ui_inGame2_circle_radiation_yellow");
                m_ind_radiation->SetColorAnimation("ui_medium_blinking_alpha", flags);
            }
            else
            {
                m_ind_radiation->InitTexture("ui_inGame2_circle_radiation_red");
                m_ind_radiation->SetColorAnimation("ui_fast_blinking_alpha", flags);
            }
        }
    }

    // Satiety icon
    if (m_ind_starvation)
    {
        const float satiety = actor->conditions().GetSatiety();
        const float satiety_critical = actor->conditions().SatietyCritical();
        const float satiety_koef =
            (satiety - satiety_critical) / (satiety >= satiety_critical ? 1 - satiety_critical : satiety_critical);
        if (satiety_koef > 0.5)
            m_ind_starvation->Show(false);
        else
        {
            m_ind_starvation->Show(true);
            if (satiety_koef > 0.0f)
                m_ind_starvation->InitTexture("ui_inGame2_circle_hunger_green");
            else if (satiety_koef > -0.5f)
                m_ind_starvation->InitTexture("ui_inGame2_circle_hunger_yellow");
            else
                m_ind_starvation->InitTexture("ui_inGame2_circle_hunger_red");
        }
    }

    // Armor broken icon
    if (m_ind_outfit_broken)
    {
        CCustomOutfit* outfit = smart_cast<CCustomOutfit*>(actor->inventory().ItemFromSlot(OUTFIT_SLOT));
        m_ind_outfit_broken->Show(false);
        if (outfit)
        {
            const float condition = outfit->GetCondition();
            if (condition < 0.75f)
            {
                m_ind_outfit_broken->Show(true);
                if (condition > 0.5f)
                    m_ind_outfit_broken->InitTexture("ui_inGame2_circle_Armorbroken_green");
                else if (condition > 0.25f)
                    m_ind_outfit_broken->InitTexture("ui_inGame2_circle_Armorbroken_yellow");
                else
                    m_ind_outfit_broken->InitTexture("ui_inGame2_circle_Armorbroken_red");
            }
        }
    }
    // Helmet broken icon
    if (m_ind_helmet_broken)
    {
        CHelmet* helmet = smart_cast<CHelmet*>(actor->inventory().ItemFromSlot(HELMET_SLOT));
        m_ind_helmet_broken->Show(false);
        if (helmet)
        {
            const float condition = helmet->GetCondition();
            if (condition < 0.75f)
            {
                m_ind_helmet_broken->Show(true);
                if (condition > 0.5f)
                    m_ind_helmet_broken->InitTexture("ui_inGame2_circle_Helmetbroken_green");
                else if (condition > 0.25f)
                    m_ind_helmet_broken->InitTexture("ui_inGame2_circle_Helmetbroken_yellow");
                else
                    m_ind_helmet_broken->InitTexture("ui_inGame2_circle_Helmetbroken_red");
            }
        }
    }

    // Weapon broken icon
    if (m_ind_weapon_broken)
    {
        u16 slot = actor->inventory().GetActiveSlot();
        m_ind_weapon_broken->Show(false);
        if (slot == INV_SLOT_2 || slot == INV_SLOT_3)
        {
            CWeapon* weapon = smart_cast<CWeapon*>(actor->inventory().ItemFromSlot(slot));
            if (weapon)
            {
                const float condition = weapon->GetCondition();
                const float start_misf_cond = weapon->GetMisfireStartCondition();
                const float end_misf_cond = weapon->GetMisfireEndCondition();
                if (condition < start_misf_cond)
                {
                    m_ind_weapon_broken->Show(true);
                    if (condition > (start_misf_cond + end_misf_cond) / 2)
                        m_ind_weapon_broken->InitTexture("ui_inGame2_circle_Gunbroken_green");
                    else if (condition > end_misf_cond)
                        m_ind_weapon_broken->InitTexture("ui_inGame2_circle_Gunbroken_yellow");
                    else
                        m_ind_weapon_broken->InitTexture("ui_inGame2_circle_Gunbroken_red");
                }
            }
        }
    }

    // Overweight icon
    if (m_ind_overweight)
    {
        const float cur_weight = actor->inventory().TotalWeight();
        const float max_weight = actor->MaxWalkWeight();
        m_ind_overweight->Show(false);
        if (cur_weight >= max_weight - 10.0f && IsGameTypeSingle())
        {
            m_ind_overweight->Show(true);
            if (cur_weight > max_weight)
                m_ind_overweight->InitTexture("ui_inGame2_circle_Overweight_red");
            // else if(cur_weight>max_weight-10.0f)
            //	m_ind_overweight->InitTexture("ui_inGame2_circle_Overweight_yellow");
            else
                m_ind_overweight->InitTexture("ui_inGame2_circle_Overweight_yellow");
        }
    }
}

void CUIMainIngameWnd::UpdateQuickSlots(const CActor* actor)
{
    int i = 1;
    string32 tmp;

    for (const auto& slot : m_quick_slots_texts)
    {
        xr_sprintf(tmp, "quick_use_str_%d", i);
        pcstr str = StringTable().translate(tmp).c_str();
        if (str[0] == GAME_ACTION_MARK && str[1] != '\0')
            str = GetActionBinding(static_cast<EGameActions>(static_cast<u8>(str[1])));
        strncpy_s(tmp, sizeof(tmp), str, 3);
        tmp[3] = '\0';
        for (int k = 0; tmp[k]; ++k)
        {
            if (tmp[k] == ',')
            {
                tmp[k] = '\0';
                break;
            }
        }
        slot->SetText(tmp);
        ++i;
    }

    if (!actor)
        return;

    i = -1;
    for (const auto& slot : m_quick_slots_icons)
    {
        ++i;
        CUIStatic* wnd = smart_cast<CUIStatic*>(slot->FindChild("counter"));
        if (wnd)
        {
            shared_str item_name = g_quick_use_slots[i];
            if (item_name.size())
            {
                const u32 count = actor->inventory().dwfGetSameItemCount(item_name.c_str(), true);
                string32 str;
                xr_sprintf(str, "x%d", count);
                wnd->TextItemControl()->SetText(str);
                wnd->Show(true);

                slot->SetShader(InventoryUtilities::GetEquipmentIconsShader());
                Frect texture_rect;
                texture_rect.x1 = pSettings->r_float(item_name, "inv_grid_x") * INV_GRID_WIDTH;
                texture_rect.y1 = pSettings->r_float(item_name, "inv_grid_y") * INV_GRID_HEIGHT;
                texture_rect.x2 = pSettings->r_float(item_name, "inv_grid_width") * INV_GRID_WIDTH;
                texture_rect.y2 = pSettings->r_float(item_name, "inv_grid_height") * INV_GRID_HEIGHT;
                texture_rect.rb.add(texture_rect.lt);
                slot->SetTextureRect(texture_rect);
                slot->TextureOn();
                slot->SetStretchTexture(true);
                if (!count)
                {
                    wnd->SetTextureColor(color_rgba(255, 255, 255, 0));
                    wnd->TextItemControl()->SetTextColor(color_rgba(255, 255, 255, 0));
                    slot->SetTextureColor(color_rgba(255, 255, 255, 100));
                }
                else
                {
                    wnd->SetTextureColor(color_rgba(255, 255, 255, 255));
                    wnd->TextItemControl()->SetTextColor(color_rgba(255, 255, 255, 255));
                    slot->SetTextureColor(color_rgba(255, 255, 255, 255));
                }
            }
            else
            {
                wnd->Show(false);
                slot->SetTextureColor(color_rgba(255, 255, 255, 0));
                //slot->Show(false);
            }
        }
    }
}

void CUIMainIngameWnd::DrawMainIndicatorsForInventory(const CActor* actor)
{
    if (!actor)
        return;

    UpdateQuickSlots(actor);
    UpdateBoosterIndicators(actor->conditions().GetCurBoosterInfluences());

    for (const auto& slot : m_quick_slots_icons)
        slot->Draw();

    for (const auto& slot : m_quick_slots_texts)
        slot->Draw();

    if (m_ind_boost_psy && m_ind_boost_psy->IsShown())
    {
        m_ind_boost_psy->Update();
        m_ind_boost_psy->Draw();
    }

    if (m_ind_boost_radia && m_ind_boost_radia->IsShown())
    {
        m_ind_boost_radia->Update();
        m_ind_boost_radia->Draw();
    }

    if (m_ind_boost_chem && m_ind_boost_chem->IsShown())
    {
        m_ind_boost_chem->Update();
        m_ind_boost_chem->Draw();
    }

    if (m_ind_boost_wound && m_ind_boost_wound->IsShown())
    {
        m_ind_boost_wound->Update();
        m_ind_boost_wound->Draw();
    }

    if (m_ind_boost_weight && m_ind_boost_weight->IsShown())
    {
        m_ind_boost_weight->Update();
        m_ind_boost_weight->Draw();
    }

    if (m_ind_boost_health && m_ind_boost_health->IsShown())
    {
        m_ind_boost_health->Update();
        m_ind_boost_health->Draw();
    }

    if (m_ind_boost_power && m_ind_boost_power->IsShown())
    {
        m_ind_boost_power->Update();
        m_ind_boost_power->Draw();
    }

    if (m_ind_boost_rad && m_ind_boost_rad->IsShown())
    {
        m_ind_boost_rad->Update();
        m_ind_boost_rad->Draw();
    }

    m_ui_hud_states->DrawZoneIndicators();
}

void CUIMainIngameWnd::UpdateBoosterIndicators(const CEntityCondition::BOOSTER_MAP& influences)
{
    if (m_ind_boost_psy)
        m_ind_boost_psy->Show(false);
    if (m_ind_boost_radia)
        m_ind_boost_radia->Show(false);
    if (m_ind_boost_chem)
        m_ind_boost_chem->Show(false);
    if (m_ind_boost_wound)
        m_ind_boost_wound->Show(false);
    if (m_ind_boost_weight)
        m_ind_boost_weight->Show(false);
    if (m_ind_boost_health)
        m_ind_boost_health->Show(false);
    if (m_ind_boost_power)
        m_ind_boost_power->Show(false);
    if (m_ind_boost_rad)
        m_ind_boost_rad->Show(false);

    LPCSTR str_flag = "ui_slow_blinking_alpha";
    u8 flags = 0;
    flags |= LA_CYCLIC;
    flags |= LA_ONLYALPHA;
    flags |= LA_TEXTURECOLOR;

    for(const auto& [_, booster] : influences)
    {
        switch (booster.m_type)
        {
        case eBoostHpRestore:
        {
            if (m_ind_boost_health)
            {
                m_ind_boost_health->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_health->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_health->ResetColorAnimation();
            }
            break;
        }
        case eBoostPowerRestore:
        {
            if (m_ind_boost_power)
            {
                m_ind_boost_power->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_power->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_power->ResetColorAnimation();
            }
            break;
        }
        case eBoostRadiationRestore:
        {
            if (m_ind_boost_rad)
            {
                m_ind_boost_rad->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_rad->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_rad->ResetColorAnimation();
            }
            break;
        }
        case eBoostBleedingRestore:
        {
            if (m_ind_boost_wound)
            {
                m_ind_boost_wound->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_wound->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_wound->ResetColorAnimation();
            }
            break;
        }
        case eBoostMaxWeight:
        {
            if (m_ind_boost_weight)
            {
                m_ind_boost_weight->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_weight->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_weight->ResetColorAnimation();
            }
            break;
        }
        case eBoostRadiationImmunity:
        case eBoostRadiationProtection:
        {
            if (m_ind_boost_radia)
            {
                m_ind_boost_radia->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_radia->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_radia->ResetColorAnimation();
            }
            break;
        }
        case eBoostTelepaticImmunity:
        case eBoostTelepaticProtection:
        {
            if (m_ind_boost_psy)
            {
                m_ind_boost_psy->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_psy->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_psy->ResetColorAnimation();
            }
            break;
        }
        case eBoostChemicalBurnImmunity:
        case eBoostChemicalBurnProtection:
        {
            if (m_ind_boost_chem)
            {
                m_ind_boost_chem->Show(true);
                if (booster.fBoostTime <= 3.0f)
                    m_ind_boost_chem->SetColorAnimation(str_flag, flags);
                else
                    m_ind_boost_chem->ResetColorAnimation();
            }
            break;
        }
        }
    }
}
